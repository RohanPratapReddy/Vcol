/* ucred.c: the encrypted file of users, see ucred.h. Part of vcol.c, after utils/seal/seal.c (keys, encryption) and db/code/rights.c (the words of the rights) */
#ifndef VCOL_UTILS_INSIDE
typedef int vuc_part_of_vcol_c;
#else
#include "ucred.h"
#define VUC_FILE "ucred.vcol"
#define VUC_MOST 100000u                                              /* users */
#define VUC_WAIT_MS 3000
#define VUC_KEY_LEAST 12                                              /* bytes of the password of the file */
#define VUC_PW_LEAST 8
#define VUC_PW_MOST 1024
enum { VUC_MEM = 19456, VUC_PASSES = 2, VUC_LANES = 1 };              /* Argon2id, as in rights.c */
enum { VN_STATUS, VN_CHANGE, VN_FAILED, VN_LOCKED, VN_CREATED, VN_CHANGED, VN_PASSWORD, VN_LOGIN, VN_N };

/* one user, on pages of its own that are kept out of swap and core dumps where the system allows it. Texts end with 0, "": none */
typedef struct {
    int64_t idx, num[VN_N];
    char name[201], email[255], oauth[770], hash[160], net[65], permissions[VUC_RIGHTS], policies[1025];      /* oauth: issuer, a space, subject. net: the fingerprint of a key */
} VucUser;
struct VucStore {
    pthread_mutex_t mu; char *path; const VslKey *key;
    uint8_t id[16]; uint64_t number;                                  /* of the seal */
    uint64_t ino, size; int64_t mtime;                                /* of the file that is in memory here: another one stands there as soon as somebody has written */
    int64_t next; int dirty; VucUser **u; uint32_t n, cap;
    VucUser *own;                                                     /* row 0. Its permissions: a line for each provider, NAME ISSUER CLIENT_ID SECRET with tabs between them; its hash and net stay empty */
    uint8_t *data;                                                    /* VFI_KEY bytes: what protected databases are encrypted with */
};
/* the columns of the table. Row 0 is no user: its policies say {"format":1,"next":N,"data":HEX}, N: the number of the next user, HEX: the key of protected databases */
static const char *const vuc_nums[VN_N] = {"status", "must_change", "failed_logins", "locked_until_ms", "created_ms", "changed_ms", "password_ms", "last_login_ms"};
static const struct { const char *name; size_t at, room; } vuc_texts[] = {
    {"user_name", offsetof(VucUser, name), 201}, {"user_email", offsetof(VucUser, email), 255}, {"user_oauth", offsetof(VucUser, oauth), 770}, {"password_hash", offsetof(VucUser, hash), 160},
    {"net_key", offsetof(VucUser, net), 65}, {"permissions", offsetof(VucUser, permissions), VUC_RIGHTS}, {"policies", offsetof(VucUser, policies), 1025}
};
enum { VUC_TEXTS = sizeof vuc_texts / sizeof *vuc_texts, VUC_COLS = 1 + VN_N + VUC_TEXTS };

static VucUser *vuc_new(void) { return (VucUser *)vsl_secret(sizeof(VucUser)); }
static void vuc_free(VucUser *u) { vsl_secret_free(u, sizeof(VucUser)); }
static void vuc_wipe(void *p, uint64_t n) { if (p && n) OPENSSL_cleanse(p, (size_t)n); }
static int vuc_nomem(char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_LIMIT, "out of memory"); }
static void vuc_audit(const VucStore *c, const char *what, int64_t idx, int rc) { if (vlog_audit_on()) vaud_call(what, VCOL_SUB_SEAL, c->path, (uint64_t)idx, rc); }      /* the number of the user, never a name */

/* ================================================================ policies */

typedef struct { int64_t max_failed, lock_minutes, password_days, expires_ms, idle_minutes; int sign_in; } VucPolicy;      /* sign_in: 0 any, 1 password, 2 oauth, 3 key */
static int vuc_policy(const char *text, VucPolicy *p, char *err, size_t errlen) {
    static const struct { const char *name; int64_t least, most; } known[] = {{"max_failed", 1, 100}, {"lock_minutes", 1, 10080}, {"password_days", 0, 3650}, {"expires_ms", 0, INT64_MAX}, {"idle_minutes", 0, 1440}};
    static const char *const how[] = {"any", "password", "oauth", "key"};
    int64_t *const to[] = {&p->max_failed, &p->lock_minutes, &p->password_days, &p->expires_ms, &p->idle_minutes};
    WJDoc d;
    int rc = VU_OK;
    memset(p, 0, sizeof *p); p->max_failed = 5; p->lock_minutes = 15; p->idle_minutes = 30;
    if (!*text) return VU_OK;
    wj_init(&d);
    const int64_t root = wj_parse(&d, (const uint8_t *)text, strlen(text));
    if (root < 0 || d.node[root].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "policies are a JSON object, like {\"max_failed\": 5}");
    else {
        uint64_t *k = NULL, *v = NULL;
        const uint32_t n = wj_items(&d, (uint64_t)root, &k, &v);
        for (uint32_t q = 0; q < n && !rc; q++) {
            const WJNode *a = &d.node[k[q]], *x = &d.node[v[q]];
            const char *name = (const char *)d.text + a->v.s.a;
            const uint64_t len = a->v.s.b;
            int hit = 0;
            for (size_t j = 0; j < sizeof known / sizeof *known; j++) if (len == strlen(known[j].name) && !memcmp(name, known[j].name, (size_t)len)) {
                hit = 1;
                if (x->t != WJ_INT || x->v.i < known[j].least || x->v.i > known[j].most) rc = vu_fail(err, errlen, VU_E_ARG, "policies: %s is a whole number from %lld to %lld", known[j].name, (long long)known[j].least, (long long)known[j].most);
                else *to[j] = x->v.i;
            }
            if (!hit && len == 7 && !memcmp(name, "sign_in", 7)) {
                int z = -1;
                for (int j = 0; j < 4; j++) if (x->t == WJ_STR && x->v.s.b == strlen(how[j]) && !memcmp(d.text + x->v.s.a, how[j], strlen(how[j]))) z = j;
                hit = 1;
                if (z < 0) rc = vu_fail(err, errlen, VU_E_ARG, "policies: sign_in is \"any\", \"password\", \"oauth\" or \"key\""); else p->sign_in = z;
            }
            if (!hit) rc = vu_fail(err, errlen, VU_E_ARG, "policies: '%.*s' is not known, so nobody would keep it. Known: max_failed, lock_minutes, password_days, expires_ms, idle_minutes, sign_in", (int)(len < 60 ? len : 60), name);
        }
        free(k); free(v);
    }
    wj_free(&d);
    return rc;
}

/* ================================================================ the file */

int vuc_place(char **path, char *err, size_t errlen) {
    VU_ERR;
    char *d;
    if (!path) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *path = NULL;
    const int rc = vos_dir(VOS_DATA, 0, &d, err, errlen);
    if (rc) return rc;
    *path = vu_path(d, VUC_FILE);
    free(d);
    return VU_OK;
}
/* the table as a whole file in memory. Free it with vuc_wipe and free */
static int vuc_image(const VucStore *c, uint8_t **out, uint64_t *len, char *err, size_t errlen) {
    const uint64_t rows = (uint64_t)c->n + 1;
    VucUser *zero = c->own;
    int64_t *num = (int64_t *)edit_xcalloc((size_t)rows * (1 + VN_N) * sizeof *num);
    uint64_t *ends = (uint64_t *)edit_xcalloc((size_t)rows * VUC_TEXTS * sizeof *ends);
    char *text[VUC_TEXTS] = {NULL};
    W5In in[VUC_COLS];
    W5Sink k = {NULL, 0, 0}, *was = w5_sink;
    int rc = VU_OK;
    *out = NULL; *len = 0;
    {
        const int n = snprintf(zero->policies, sizeof zero->policies, "{\"format\":1,\"next\":%lld,\"data\":\"", (long long)c->next);
        for (int z = 0; z < VFI_KEY; z++) snprintf(zero->policies + n + 2 * z, 3, "%02x", c->data[z]);
        memcpy(zero->policies + n + 2 * VFI_KEY, "\"}", 3);
    }
    memset(in, 0, sizeof in);
    for (uint32_t q = 0; q < 1 + VN_N; q++) {
        const char *name = q ? vuc_nums[q - 1] : "user_idx";
        int64_t *to = num + (size_t)rows * q;
        for (uint64_t r = 0; r < rows; r++) { const VucUser *u = r ? c->u[r - 1] : zero; to[r] = q ? u->num[q - 1] : u->idx; }
        in[q].kind = W5I_NUMBERS; in[q].name = (const uint8_t *)name; in[q].name_len = (uint32_t)strlen(name); in[q].rows = rows; in[q].nk = 'i'; in[q].nw = 8; in[q].values = to;
    }
    for (uint32_t q = 0; q < VUC_TEXTS; q++) {
        W5In *x = &in[1 + VN_N + q];
        uint64_t *e = ends + (size_t)rows * q, n = 0;
        for (uint64_t r = 0; r < rows; r++) e[r] = n += strlen((const char *)(r ? c->u[r - 1] : zero) + vuc_texts[q].at);
        text[q] = (char *)edit_xmalloc((size_t)n + 1);                /* its whole size at once: nothing is left behind by growing */
        for (uint64_t r = 0; r < rows; r++) { const uint64_t a = r ? e[r - 1] : 0; memcpy(text[q] + a, (const char *)(r ? c->u[r - 1] : zero) + vuc_texts[q].at, (size_t)(e[r] - a)); }
        x->kind = W5I_TEXT; x->name = (const uint8_t *)vuc_texts[q].name; x->name_len = (uint32_t)strlen(vuc_texts[q].name); x->rows = rows; x->bytes = (const uint8_t *)text[q]; x->ends = e;
    }
    W5Write w;
    w5_write_defaults(&w);
    w.vocabulary = 0;
    k.cap = 256u << 10;                                               /* more than it needs, so that growing leaves no copy behind */
    for (uint32_t q = 0; q < VUC_TEXTS; q++) k.cap += ends[(size_t)rows * q + rows - 1];
    k.cap += rows * 256; k.p = (uint8_t *)edit_xmalloc((size_t)k.cap);
    w5_sink = &k;
    if (write_in(VUC_FILE, in, VUC_COLS, &w, err, errlen)) rc = vu_classify(0, err);
    w5_sink = was;
    if (rc) { vuc_wipe(k.p, k.n); free(k.p); } else { *out = k.p; *len = k.n; }
    for (uint32_t q = 0; q < VUC_TEXTS; q++) if (text[q]) { vuc_wipe(text[q], ends[(size_t)rows * q + rows - 1]); free(text[q]); }
    vuc_wipe(num, rows * (1 + VN_N) * sizeof *num); free(num); free(ends);
    return rc;
}
static int vuc_seen(VucStore *c) {                                   /* remembers which file it is. 1: it is another one than before, -1: errno */
    V9Stat st;
    if (v9_stat(c->path, &st)) return -1;
    const uint64_t ino = (uint64_t)st.st_ino, size = (uint64_t)st.st_size;
    const int64_t at = vu_mtime_ns(&st);
    const int other = ino != c->ino || size != c->size || at != c->mtime;
    c->ino = ino; c->size = size; c->mtime = at;
    return other;
}
/* encrypts all of it and puts it in the place of the old file, in one step. With the mutex and the lock of the file */
static int vuc_save(VucStore *c, char *err, size_t errlen) {
    uint8_t *b;
    uint64_t n;
    if (c->number == UINT64_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "users: no higher number is left");
    int rc = vuc_image(c, &b, &n, err, errlen);
    if (rc) return rc;
    VslSeal o;
    memset(&o, 0, sizeof o);
    o.keys = &c->key; o.nkeys = 1; o.level = 3; o.file = VUC_FILE;
    if (c->key->kind == VSL_PRIVATE) { o.to = &c->key; o.nto = 1; }
    rc = vsl_shut(b, n, &o, c->number + 1, c->id, c->path, err, errlen);
    vuc_wipe(b, n); free(b);
    if (!rc) { c->number++; c->dirty = 0; (void)vuc_seen(c); }
    return rc;
}
static int vuc_odd(const char *what, char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_CORRUPT, "users: this is no table of users: %s", what); }
static int vuc_col(W5Many *s, const char *name, uint64_t rows, W5Val *v, char *err, size_t errlen) {
    const int64_t col = w5set_find_name(s, (const uint8_t *)name, (uint32_t)strlen(name));
    if (col < 0) return vuc_odd(name, err, errlen);
    return w5set_values(s, (uint32_t)col, 0, rows, v, err, errlen) ? vu_classify(0, err) : VU_OK;
}
static void vuc_val_free(W5Val *v) { if (v->bytes && v->ends && v->rows) vuc_wipe(v->bytes, v->ends[v->rows - 1]); w5v_free(v); }
static int vuc_read(VucStore *c, W5Many *s, char *err, size_t errlen) {
    const uint64_t rows = w5set_rows(s);
    VucUser *const zero = c->own;
    int rc = VU_OK;
    if (!rows || rows > (uint64_t)VUC_MOST + 1) return vuc_odd("its rows", err, errlen);
    c->cap = (uint32_t)rows; c->u = (VucUser **)edit_xcalloc((size_t)c->cap * sizeof *c->u);
    for (; c->n + 1 < rows; c->n++) if (!(c->u[c->n] = vuc_new())) return vuc_nomem(err, errlen);
    for (uint32_t q = 0; q < 1 + VN_N && !rc; q++) {
        W5Val v;
        const char *name = q ? vuc_nums[q - 1] : "user_idx";
        if ((rc = vuc_col(s, name, rows, &v, err, errlen))) break;
        if (v.kind != W5V_NUMBERS || v.k != 'i' || v.w != 8 || v.valid || v.rows != rows) rc = vuc_odd(name, err, errlen);
        else for (uint64_t r = 0; r < rows; r++) { VucUser *u = r ? c->u[r - 1] : zero; memcpy(q ? &u->num[q - 1] : &u->idx, v.data + 8 * r, 8); }
        vuc_val_free(&v);
    }
    for (uint32_t q = 0; q < VUC_TEXTS && !rc; q++) {
        W5Val v;
        if ((rc = vuc_col(s, vuc_texts[q].name, rows, &v, err, errlen))) break;
        if (v.kind != W5V_BYTES || v.valid || v.rows != rows) rc = vuc_odd(vuc_texts[q].name, err, errlen);
        for (uint64_t r = 0; r < rows && !rc; r++) {
            const uint64_t a = r ? v.ends[r - 1] : 0, n = v.ends[r] - a;
            if (n >= vuc_texts[q].room || (n && memchr(v.bytes + a, 0, (size_t)n))) rc = vuc_odd(vuc_texts[q].name, err, errlen);
            else if (n) memcpy((char *)(r ? c->u[r - 1] : zero) + vuc_texts[q].at, v.bytes + a, (size_t)n);      /* the 0 behind it is there: the memory was empty */
        }
        vuc_val_free(&v);
    }
    if (!rc) {
        long long format = 0, next = 0;
        int at = 0, bad = zero->idx || sscanf(zero->policies, "{\"format\":%lld,\"next\":%lld,\"data\":\"%n", &format, &next, &at) != 2 || !at || next < 1;
        if (!bad && format != 1) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "users: written by a newer version of Vcol");
        bad = bad || strspn(zero->policies + at, "0123456789abcdef") != 2 * VFI_KEY;
        for (int k = 0; k < VFI_KEY && !bad; k++) { unsigned v = 0; bad = sscanf(zero->policies + at + 2 * k, "%2x", &v) != 1; c->data[k] = (uint8_t)v; }
        if (!rc && bad) rc = vuc_odd("its first row", err, errlen);
        c->next = next;
    }
    for (uint32_t k = 0; k < c->n && !rc; k++) {
        const VucUser *u = c->u[k];
        VucPolicy p;
        if (u->idx < 1 || u->idx >= c->next || (k && u->idx <= c->u[k - 1]->idx) || !*u->name || (*u->hash && strncmp(u->hash, "$argon2id$", 10)) || (u->num[VN_STATUS] != VUC_ACTIVE && u->num[VN_STATUS] != VUC_OFF)) rc = vuc_odd("a user", err, errlen);
        else if (vuc_policy(u->policies, &p, err, errlen)) rc = VU_E_CORRUPT;
    }
    return rc;
}
/* what was read goes; the place, the key and the mutex stay */
static void vuc_empty(VucStore *c) {
    for (uint32_t k = 0; k < c->n; k++) vuc_free(c->u[k]);
    vuc_free(c->own); vsl_secret_free(c->data, VFI_KEY); free(c->u);
    c->u = NULL; c->own = NULL; c->data = NULL; c->n = c->cap = 0;
}
static int vuc_room(VucStore *c, char *err, size_t errlen) { return (c->own = vuc_new()) && (c->data = (uint8_t *)vsl_secret(VFI_KEY)) ? VU_OK : vuc_nomem(err, errlen); }
static void vuc_drop(VucStore *c) {
    vuc_empty(c);
    pthread_mutex_destroy(&c->mu);
    free(c->path); free(c);
}
static int vuc_key_ok(const VslKey *k, char *err, size_t errlen) {
    if (!k || !vsl_key_private(k)) return vu_fail(err, errlen, VU_E_ARG, "users: a password or a private key is needed");
    if (k->kind == VSL_PASSWORD && k->pwn < VUC_KEY_LEAST) return vu_fail(err, errlen, VU_E_ARG, "users: the password of the file has %d bytes or more: whoever has a copy can try as many as they like", VUC_KEY_LEAST);
    return VU_OK;
}
/* the file as it is now, into c, which has nothing of it. It is always there whole, so no lock is needed: a writer puts a new one in its place in one step */
static int vuc_load(VucStore *c, char *err, size_t errlen) {
    VslOpen o;
    VslInfo i;
    char *name = NULL;
    int rc = vuc_room(c, err, errlen);
    if (rc) return rc;
    if (vuc_seen(c) < 0) return errno == ENOENT ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no file of users", c->path) : VU_SYS(c->path);      /* looked at first: if it changes meanwhile, the next look says so */
    memset(&o, 0, sizeof o); memset(&i, 0, sizeof i);
    o.keys = &c->key; o.nkeys = 1; o.remember = 1; o.file = VUC_FILE;
    rc = vsl_mount(c->path, &o, &name, &i, err, errlen);              /* decrypted in memory, piece by piece, and every piece compared */
    if (!rc && (i.level != 3 || i.kind != VSL_IMAGE)) rc = vuc_odd("it is not encrypted", err, errlen);
    if (!rc) {
        W5Many *s = w5set_open(name, 2, err, errlen);
        if (!s) rc = vu_classify(0, err); else { rc = vuc_read(c, s, err, errlen); w5set_close(s); }
        if (rc) vfi_clean(err);
    }
    if (name) vsl_unmount(name);
    memcpy(c->id, i.id, 16); c->number = i.number;
    return rc;
}
static int vuc_lock(const VucStore *c, W5Lock *l, char *err, size_t errlen) {      /* one writer at a time. A lock of its own name: the seal and the reader take the usual ones */
    char *n = vu_join(c->path, ".open");
    l->fd = l->mutex = -1;
    const int r = lock_writers(n, VUC_WAIT_MS, &l->mutex);
    int rc = VU_OK;
    if (r) { l->mutex = -1; if (r == LK_SYS) rc = VU_SYS(n); else rc = vu_fail(err, errlen, VU_E_BUSY, "%s: another program is changing it", c->path); }
    free(n);
    return rc;
}
/* with the mutex: what another program has written meanwhile is read. After an error c is as it was, but nobody may go on with it: a right that was taken away must not count any more */
static int vuc_fresh(VucStore *c, char *err, size_t errlen) {
    VucStore t = *c;
    const int other = vuc_seen(&t);
    if (!other && c->own) return VU_OK;
    if (other < 0) return vu_fail(err, errlen, VU_E_PERM, "the file of users is gone");
    t.u = NULL; t.own = NULL; t.data = NULL; t.n = t.cap = 0;
    int rc = vuc_load(&t, err, errlen);
    if (!rc && (memcmp(t.id, c->id, 16) || memcmp(t.data, c->data, VFI_KEY))) rc = vu_fail(err, errlen, VU_E_PERM, "this is another file of users than before: start again");
    if (rc) { vuc_empty(&t); return rc; }
    for (uint32_t k = 0, z = 0; k < t.n && c->dirty; k++) {           /* times and wrong passwords that only this program knows */
        VucUser *u = t.u[k];
        while (z < c->n && c->u[z]->idx < u->idx) z++;
        const VucUser *w = z < c->n && c->u[z]->idx == u->idx ? c->u[z] : NULL;
        if (!w) continue;
        if (w->num[VN_LOGIN] > u->num[VN_LOGIN]) u->num[VN_LOGIN] = w->num[VN_LOGIN];
        if (strcmp(w->hash, u->hash)) continue;                       /* a new password counts from the beginning */
        if (w->num[VN_FAILED] > u->num[VN_FAILED]) u->num[VN_FAILED] = w->num[VN_FAILED];
        if (w->num[VN_LOCKED] > u->num[VN_LOCKED]) u->num[VN_LOCKED] = w->num[VN_LOCKED];
    }
    vuc_empty(c);
    c->u = t.u; c->own = t.own; c->data = t.data; c->n = t.n; c->cap = t.cap; c->next = t.next; c->number = t.number; c->ino = t.ino; c->size = t.size; c->mtime = t.mtime;
    return VU_OK;
}
/* every call: the mutex, and the file as it is now. l: it is going to change it; the lock is held until vuc_leave. After an error there is nothing to leave */
static int vuc_enter(VucStore *c, W5Lock *l, char *err, size_t errlen) {
    pthread_mutex_lock(&c->mu);
    int rc = l ? vuc_lock(c, l, err, errlen) : VU_OK;
    if (!rc && (rc = vuc_fresh(c, err, errlen)) && l) w5box_unlock(l);
    if (rc) pthread_mutex_unlock(&c->mu);
    return rc;
}
static void vuc_leave(VucStore *c, W5Lock *l) { if (l) w5box_unlock(l); pthread_mutex_unlock(&c->mu); }
static int vuc_flush(VucStore *c, char *err, size_t errlen) {        /* with the mutex: what waited goes to the disk. The users in memory may be others afterwards */
    W5Lock l;
    int rc = vuc_lock(c, &l, err, errlen);
    if (rc) return rc;
    if (!(rc = vuc_fresh(c, err, errlen))) rc = vuc_save(c, err, errlen);
    w5box_unlock(&l);
    return rc;
}
int vuc_open(VucStore **out, const VslKey *key, int how, char *err, size_t errlen) {
    VU_ERR;
    if (!out || (how != VUC_OPEN && how != VUC_CREATE)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    int rc = how == VUC_CREATE ? vuc_key_ok(key, err, errlen) : key && vsl_key_private(key) ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "users: a password or a private key is needed");
    if (rc) return rc;
    VucStore *c = (VucStore *)edit_xcalloc(sizeof *c);
    c->key = key; c->next = 1;
    pthread_mutex_init(&c->mu, NULL);
    if (how == VUC_CREATE) { char *d; if ((rc = vos_dir(VOS_DATA, 1, &d, err, errlen))) goto bad; free(d); }
    if ((rc = vuc_place(&c->path, err, errlen))) goto bad;
    if (how == VUC_CREATE) {
        W5Lock l;
        if ((rc = vuc_lock(c, &l, err, errlen))) goto bad;
        const int is = vu_exists(c->path);
        if (is < 0) rc = VU_SYS(c->path);
        else if (is) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it is there already", c->path);
        else if (!(rc = vuc_room(c, err, errlen))) rc = v9_random_bytes(c->id, 16) || v9_random_bytes(c->data, VFI_KEY) ? vu_fail(err, errlen, VU_E_OTHER, "the system gives no random numbers") : vuc_save(c, err, errlen);
        w5box_unlock(&l);
    } else rc = vuc_load(c, err, errlen);
    if (rc) goto bad;
    *out = c;
    return VU_OK;
bad:
    vuc_drop(c);
    return rc;
}
int vuc_close(VucStore *c, char *err, size_t errlen) {
    VU_ERR;
    if (!c) return VU_OK;
    pthread_mutex_lock(&c->mu);
    const int rc = c->dirty ? vuc_flush(c, err, errlen) : VU_OK;      /* nothing changed: what is on the disk is encrypted already, and right */
    pthread_mutex_unlock(&c->mu);
    vuc_drop(c);
    return rc;
}
int vuc_rekey(VucStore *c, const VslKey *key, char *err, size_t errlen) {
    VU_ERR;
    if (!c) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    int rc = vuc_key_ok(key, err, errlen);
    W5Lock l;
    if (rc || (rc = vuc_enter(c, &l, err, errlen))) return rc;
    const VslKey *was = c->key;
    c->key = key;
    if ((rc = vuc_save(c, err, errlen))) c->key = was;
    vuc_audit(c, "users.key", 0, rc);
    vuc_leave(c, &l);
    return rc;
}

/* ================================================================ users */

static int64_t vuc_at(const VucStore *c, int64_t idx) {              /* they stand in the order of their numbers. -1: nobody */
    uint32_t a = 0, z = c->n;
    while (a < z) { const uint32_t m = a + (z - a) / 2; if (c->u[m]->idx < idx) a = m + 1; else z = m; }
    return a < c->n && c->u[a]->idx == idx ? (int64_t)a : -1;
}
static int64_t vuc_named(const VucStore *c, const char *name) {
    const int mail = strchr(name, '@') != NULL;                       /* a name has none, so nobody can be called like the address of somebody else */
    for (uint32_t k = 0; k < c->n && *name; k++) if (!v9_strcasecmp(mail ? c->u[k]->email : c->u[k]->name, name)) return k;
    return -1;
}
static int vuc_none(int64_t idx, char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no user %lld", (long long)idx); }
/* a text of one line. spaces: they may stand in it */
static int vuc_text(const char *what, const char *s, size_t room, int spaces, char *to, char *err, size_t errlen) {
    const size_t n = strlen(s);
    if (n >= room) return vu_fail(err, errlen, VU_E_LIMIT, "%s has at most %llu bytes", what, VU_U(room - 1));
    if (!wj_utf8((const uint8_t *)s, n)) return vu_fail(err, errlen, VU_E_ARG, "%s is no UTF-8", what);
    for (size_t k = 0; k < n; k++) if ((uint8_t)s[k] < 32 || s[k] == 127 || (!spaces && s[k] == ' ')) return vu_fail(err, errlen, VU_E_ARG, "%s cannot have %s", what, s[k] == ' ' ? "spaces" : "control characters");
    memmove(to, s, n + 1);
    return VU_OK;
}
/* every rule is looked at. say (or NULL): the same in the usual words. bits: all rights that stand in it, wherever they hold */
static int vuc_rights(const char *s, uint32_t *bits, WJBuf *say, char *err, size_t errlen) {
    RgRule r;
    int k;
    *bits = 0;
    while ((k = rg_rule(&s, &r, err, errlen)) > 0) { *bits |= r.bits; if (say) rg_rule_say(&r, say); rg_rule_free(&r); }
    rg_rule_free(&r);
    return k;
}
static int vuc_hash(const char *pw, char out[160], char *err, size_t errlen) {
    uint8_t salt[16];
    const size_t n = strlen(pw);
    if (n < VUC_PW_LEAST || n > VUC_PW_MOST) return vu_fail(err, errlen, VU_E_ARG, "a password has %d to %d bytes", VUC_PW_LEAST, VUC_PW_MOST);
    if (v9_random_bytes(salt, 16)) return vu_fail(err, errlen, VU_E_OTHER, "the system gives no random numbers");
    memset(out, 0, 160);
    return vsl_argon2id_hash_encoded(VUC_PASSES, VUC_MEM, VUC_LANES, pw, n, salt, 16, 32, out, 160) == ARGON2_OK ? VU_OK : vu_fail(err, errlen, VU_E_LIMIT, "no memory for the password");
}
/* what s says goes into u, which is a copy. Everything is looked at before anything of the file changes */
static int vuc_apply(const VucStore *c, VucUser *u, const VucSet *s, char *err, size_t errlen) {
    const int64_t now = vu_now_ms();
    VucPolicy p;
    uint32_t bits;
    int rc = VU_OK;
    if (s->name) rc = vuc_text("a name", s->name, sizeof u->name, 1, u->name, err, errlen);
    if (!rc && (!*u->name || *u->name == ' ' || u->name[strlen(u->name) - 1] == ' ' || strchr(u->name, '@'))) rc = vu_fail(err, errlen, VU_E_ARG, "a user needs a name, without @ and without spaces at its ends");
    if (!rc && s->email) {
        rc = vuc_text("an e-mail address", s->email, sizeof u->email, 0, u->email, err, errlen);
        const char *at = strchr(u->email, '@');
        if (!rc && *u->email && (!at || at == u->email || !at[1] || strchr(at + 1, '@'))) rc = vu_fail(err, errlen, VU_E_ARG, "this is no e-mail address");
    }
    if (!rc && !s->oauth_issuer != !s->oauth_subject) rc = vu_fail(err, errlen, VU_E_ARG, "OAuth needs both: who the provider is (issuer), and its number for the user (subject)");
    if (!rc && s->oauth_issuer) {
        char is[513], su[256];
        if (!(rc = vuc_text("an issuer", s->oauth_issuer, sizeof is, 0, is, err, errlen)) && !(rc = vuc_text("a subject", s->oauth_subject, sizeof su, 0, su, err, errlen))) {
            if (!*is != !*su) rc = vu_fail(err, errlen, VU_E_ARG, "OAuth needs both: issuer and subject");
            else if (*is && strncmp(is, "https://", 8)) rc = vu_fail(err, errlen, VU_E_ARG, "an issuer begins with https://");
            else snprintf(u->oauth, sizeof u->oauth, "%s%s%s", is, *is ? " " : "", su);
        }
    }
    if (!rc && s->permissions) {
        WJBuf o = {NULL, 0, 0};
        char *t = (char *)edit_xmalloc(VUC_RIGHTS);
        if (!(rc = vuc_text("permissions", s->permissions, VUC_RIGHTS, 1, t, err, errlen)) && !(rc = vuc_rights(t, &bits, &o, err, errlen))) {
            wjb_put(&o, "", 1);
            if (o.n > sizeof u->permissions) rc = vu_fail(err, errlen, VU_E_LIMIT, "permissions have at most %d bytes: give rights on a folder (\"/folder/*\") in place of many files", VUC_RIGHTS - 1);
            else { memset(u->permissions, 0, sizeof u->permissions); memcpy(u->permissions, o.p, (size_t)o.n); }
        }
        free(o.p); free(t);
    }
    if (!rc && s->net_key) {
        if (*s->net_key && (strlen(s->net_key) != 64 || strspn(s->net_key, "0123456789abcdef") != 64)) rc = vu_fail(err, errlen, VU_E_ARG, "a key for vcol net is named by its fingerprint, 64 hex digits");
        else { memset(u->net, 0, sizeof u->net); memcpy(u->net, s->net_key, strlen(s->net_key)); }
    }
    if (!rc && s->policies) {
        const size_t n = strlen(s->policies);
        if (n >= sizeof u->policies) rc = vu_fail(err, errlen, VU_E_LIMIT, "policies have at most %llu bytes", VU_U(sizeof u->policies - 1));
        else memcpy(u->policies, s->policies, n + 1);
    }
    if (!rc) rc = vuc_policy(u->policies, &p, err, errlen);
    if (!rc && s->status != -1) { if (s->status != VUC_ACTIVE && s->status != VUC_OFF) rc = vu_fail(err, errlen, VU_E_ARG, "a user is active or off"); else u->num[VN_STATUS] = s->status; }
    if (rc) return rc;
    for (uint32_t k = 0; k < c->n; k++) {
        const VucUser *x = c->u[k];
        if (x->idx == u->idx) continue;
        const char *twice = !v9_strcasecmp(x->name, u->name) ? "name" : *u->email && !v9_strcasecmp(x->email, u->email) ? "e-mail address" : *u->oauth && !strcmp(x->oauth, u->oauth) ? "OAuth account" : *u->net && !strcmp(x->net, u->net) ? "key for vcol net" : NULL;
        if (twice) return vu_fail(err, errlen, VU_E_EXISTS, "user %lld has this %s already", (long long)x->idx, twice);
    }
    if (s->password) {                                                /* last: it takes the longest */
        if (!*s->password) memset(u->hash, 0, sizeof u->hash); else if ((rc = vuc_hash(s->password, u->hash, err, errlen))) return rc;
        u->num[VN_PASSWORD] = *s->password ? now : 0;
        u->num[VN_CHANGE] = u->num[VN_FAILED] = u->num[VN_LOCKED] = 0;
    }
    if (s->must_change != -1) u->num[VN_CHANGE] = s->must_change != 0 && *u->hash;
    if (!*u->hash && !*u->oauth && !*u->net) return vu_fail(err, errlen, VU_E_ARG, "a user needs a password, an OAuth account or a key for vcol net, else nobody could sign in");
    if ((p.sign_in == 1 && !*u->hash) || (p.sign_in == 2 && !*u->oauth) || (p.sign_in == 3 && !*u->net)) return vu_fail(err, errlen, VU_E_ARG, "policies: sign_in allows only what this user does not have");
    u->num[VN_CHANGED] = now;
    return VU_OK;
}
int vuc_set(VucStore *c, int64_t idx, const VucSet *s, int64_t *made, char *err, size_t errlen) {
    VU_ERR;
    if (made) *made = 0;
    if (!c || !s || idx < 0) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VucUser *u = vuc_new(), *was = NULL;
    if (!u) return vuc_nomem(err, errlen);
    W5Lock l;
    int rc = vuc_enter(c, &l, err, errlen);
    if (rc) { vuc_free(u); return rc; }
    const int64_t at = idx ? vuc_at(c, idx) : (int64_t)c->n;
    if (at < 0) rc = vuc_none(idx, err, errlen);
    else if (!idx && c->n >= VUC_MOST) rc = vu_fail(err, errlen, VU_E_LIMIT, "at most %u users", VUC_MOST);
    else if (idx) *u = *c->u[at];
    else { u->idx = c->next; u->num[VN_STATUS] = VUC_ACTIVE; u->num[VN_CREATED] = vu_now_ms(); }
    if (!rc) rc = vuc_apply(c, u, s, err, errlen);
    if (!rc) {
        if (!idx) {
            if (c->n == c->cap) { c->cap = c->cap ? 2 * c->cap : 8; c->u = (VucUser **)conv_xrealloc(c->u, (size_t)c->cap * sizeof *c->u); }
            c->u[c->n++] = u; c->next++;
        } else { was = c->u[at]; c->u[at] = u; }
        if ((rc = vuc_save(c, err, errlen))) {                        /* memory and file say the same again */
            if (!idx) { c->n--; c->next--; } else c->u[at] = was;
            was = u;
        } else if (made) *made = u->idx;
        u = NULL;
    }
    vuc_audit(c, "users.set", idx ? idx : made ? *made : 0, rc);
    vuc_leave(c, &l);
    vuc_free(u); vuc_free(was);
    return rc;
}
int vuc_remove(VucStore *c, int64_t idx, char *err, size_t errlen) {
    VU_ERR;
    if (!c) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    W5Lock l;
    int rc = vuc_enter(c, &l, err, errlen);
    if (rc) return rc;
    const int64_t at = vuc_at(c, idx);
    if (at < 0) rc = vuc_none(idx, err, errlen);
    else {
        VucUser *u = c->u[at];
        const size_t behind = (size_t)(c->n - (uint32_t)at - 1) * sizeof *c->u;
        memmove(c->u + at, c->u + at + 1, behind); c->n--;
        if ((rc = vuc_save(c, err, errlen))) { memmove(c->u + at + 1, c->u + at, behind); c->u[at] = u; c->n++; }
        else vuc_free(u);
    }
    vuc_audit(c, "users.remove", idx, rc);
    vuc_leave(c, &l);
    return rc;
}
int64_t vuc_find(VucStore *c, const char *name) {
    char e[300];
    if (!c || !name || vuc_enter(c, NULL, e, sizeof e)) return 0;
    const int64_t at = vuc_named(c, name), idx = at < 0 ? 0 : c->u[at]->idx;
    pthread_mutex_unlock(&c->mu);
    return idx;
}

/* ================================================================ signing in */

/* after the proof that it is this user: may it come in? Only here a message says why not */
static int vuc_let_in(const VucUser *u, const VucPolicy *p, int64_t now, char *err, size_t errlen) {
    if (u->num[VN_STATUS] != VUC_ACTIVE) return vu_fail(err, errlen, VU_E_PERM, "this account is switched off");
    if (p->expires_ms && now >= p->expires_ms) return vu_fail(err, errlen, VU_E_PERM, "this account has expired");
    return VU_OK;
}
int vuc_login(VucStore *c, const char *name, const char *password, int64_t *idx, int *how, char *err, size_t errlen) {
    VU_ERR;
    char hash[160] = "", e[300];
    int64_t who = 0;
    VucPolicy p;
    if (idx) *idx = 0;
    if (how) *how = VUC_IN;
    if (!c || !name || !password || !idx || !how) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    int rc = vuc_enter(c, NULL, err, errlen);
    if (rc) return rc;
    int64_t at = vuc_named(c, name);
    if (at >= 0) { who = c->u[at]->idx; memcpy(hash, c->u[at]->hash, sizeof hash); }
    pthread_mutex_unlock(&c->mu);
    /* without the mutex, so that several can sign in at once. Nobody of this name, or no password: the same work for nothing */
    const size_t n = strlen(password);
    int right = 0;
    if (*hash && n <= VUC_PW_MOST) right = vsl_argon2id_verify(hash, password, n) == ARGON2_OK;
    else { static const uint8_t salt[16]; uint8_t no[32]; (void)vsl_argon2id_hash_raw(VUC_PASSES, VUC_MEM, VUC_LANES, password, n <= VUC_PW_MOST ? n : VUC_PW_MOST, salt, 16, no, 32); OPENSSL_cleanse(no, sizeof no); }
    if ((rc = vuc_enter(c, NULL, err, errlen))) { OPENSSL_cleanse(hash, sizeof hash); return rc; }
    rc = VU_E_PERM;
    int now_out = 0;
    at = who ? vuc_at(c, who) : -1;
    if (at >= 0) {
        VucUser *u = c->u[at];
        const int64_t now = vu_now_ms();
        if (vuc_policy(u->policies, &p, e, sizeof e) || strcmp(u->hash, hash)) right = 0;      /* the password was changed meanwhile */
        else if (u->num[VN_LOCKED] > now) right = 0;                  /* also the right one, and it is not counted: guessing goes nowhere */
        else if (!right && *hash) {
            c->dirty = 1;
            if (++u->num[VN_FAILED] >= p.max_failed) { u->num[VN_FAILED] = 0; u->num[VN_LOCKED] = now + p.lock_minutes * 60000; now_out = 1; }
        }
        if (right && p.sign_in < 2 && !(rc = vuc_let_in(u, &p, now, err, errlen))) {
            u->num[VN_FAILED] = u->num[VN_LOCKED] = 0; u->num[VN_LOGIN] = now; c->dirty = 1;
            *idx = who;
            if (u->num[VN_CHANGE] || (p.password_days && now - u->num[VN_PASSWORD] >= p.password_days * 86400000)) *how = VUC_IN_CHANGE;
        }
    }
    if (now_out) (void)vuc_flush(c, e, sizeof e);                     /* at once: ending the program does not open it. If it fails, it still holds here */
    if (rc && !*err) vu_fail(err, errlen, rc, "wrong name or password, or the account is locked");
    vuc_audit(c, rc ? "users.login_wrong" : "users.login", who, rc);
    pthread_mutex_unlock(&c->mu);
    OPENSSL_cleanse(hash, sizeof hash);
    return rc;
}
int vuc_login_oauth(VucStore *c, const char *issuer, const char *subject, int64_t *idx, char *err, size_t errlen) {
    VU_ERR;
    int64_t who = 0;
    if (idx) *idx = 0;
    if (!c || !issuer || !*issuer || !subject || !*subject || !idx || strchr(issuer, ' ') || strchr(subject, ' ')) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const size_t n = strlen(issuer);
    int rc = vuc_enter(c, NULL, err, errlen);
    if (rc) return rc;
    rc = VU_E_PERM;
    for (uint32_t k = 0; k < c->n; k++) {
        VucUser *u = c->u[k];
        VucPolicy p;
        if (strncmp(u->oauth, issuer, n) || u->oauth[n] != ' ' || strcmp(u->oauth + n + 1, subject)) continue;
        const int64_t now = vu_now_ms();
        who = u->idx;
        if (!vuc_policy(u->policies, &p, err, errlen) && (p.sign_in == 0 || p.sign_in == 2) && !(rc = vuc_let_in(u, &p, now, err, errlen))) { u->num[VN_LOGIN] = now; c->dirty = 1; *idx = who; }
        break;
    }
    if (rc && !*err) vu_fail(err, errlen, rc, "nobody here signs in with this account");
    vuc_audit(c, rc ? "users.login_wrong" : "users.login", who, rc);
    pthread_mutex_unlock(&c->mu);
    return rc;
}
static int vuc_now_at(const VucUser *u, VucNow *o, char *err, size_t errlen) {
    VucPolicy p;
    uint32_t bits;
    int rc = vuc_policy(u->policies, &p, err, errlen);
    if (rc || (rc = vuc_let_in(u, &p, vu_now_ms(), err, errlen)) || (rc = vuc_rights(u->permissions, &bits, NULL, err, errlen))) return rc;
    memcpy(o->name, u->name, sizeof o->name); memcpy(o->permissions, u->permissions, sizeof o->permissions);
    o->idx = u->idx; o->idle_ms = p.idle_minutes * 60000; o->manage = (bits & RG_USERS) != 0; o->some = bits != 0;
    return VU_OK;
}
int vuc_now(VucStore *c, int64_t idx, VucNow *o, char *err, size_t errlen) {
    VU_ERR;
    if (!c || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(o, 0, sizeof *o);
    int rc = vuc_enter(c, NULL, err, errlen);
    if (rc) return rc;
    const int64_t at = vuc_at(c, idx);
    rc = at < 0 ? vu_fail(err, errlen, VU_E_PERM, "this account is not there any more") : vuc_now_at(c->u[at], o, err, errlen);
    pthread_mutex_unlock(&c->mu);
    return rc;
}
int vuc_login_key(VucStore *c, const char *fp, VucNow *o, char *err, size_t errlen) {
    VU_ERR;
    if (!c || !fp || !*fp || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(o, 0, sizeof *o);
    int rc = vuc_enter(c, NULL, err, errlen);
    if (rc) return rc;
    rc = VU_E_PERM;
    for (uint32_t k = 0; k < c->n; k++) {
        VucPolicy p;
        if (strcmp(c->u[k]->net, fp)) continue;
        if (!vuc_policy(c->u[k]->policies, &p, err, errlen) && (p.sign_in == 0 || p.sign_in == 3)) rc = vuc_now_at(c->u[k], o, err, errlen);
        break;
    }
    if (rc && !*err) vu_fail(err, errlen, rc, "no user has this key");
    pthread_mutex_unlock(&c->mu);
    return rc;
}

/* ================================================================ providers */

static const char *vuc_provider_line(const VucStore *c, const char *name) {
    const size_t n = strlen(name);
    for (const char *p = c->own->permissions; *p; p += strcspn(p, "\n"), p += *p == '\n') if (!strncmp(p, name, n) && p[n] == '\t') return p;
    return NULL;
}
int vuc_provider_set(VucStore *c, const VucProvider *v, char *err, size_t errlen) {
    VU_ERR;
    VucProvider t;
    if (!c || !v) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    int rc = vuc_text("the name of a provider", v->name, sizeof t.name, 0, t.name, err, errlen);
    if (rc || (rc = vuc_text("an issuer", v->issuer, sizeof t.issuer, 0, t.issuer, err, errlen)) || (rc = vuc_text("a client id", v->client_id, sizeof t.client_id, 0, t.client_id, err, errlen)) ||
        (rc = vuc_text("a client secret", v->client_secret, sizeof t.client_secret, 0, t.client_secret, err, errlen))) return rc;
    if (!*t.name) return vu_fail(err, errlen, VU_E_ARG, "which provider?");
    if (*t.issuer && (strncmp(t.issuer, "https://", 8) || !*t.client_id)) return vu_fail(err, errlen, VU_E_ARG, "a provider needs its issuer, https://.., and the client id that it gave to this program");
    W5Lock l;
    char *was = (char *)vsl_secret(VUC_RIGHTS), *now = (char *)vsl_secret(VUC_RIGHTS);
    if (!was || !now) { vsl_secret_free(was, VUC_RIGHTS); vsl_secret_free(now, VUC_RIGHTS); return vuc_nomem(err, errlen); }
    if (!(rc = vuc_enter(c, &l, err, errlen))) {
        const char *old = vuc_provider_line(c, t.name), *all = c->own->permissions;
        size_t a = old ? (size_t)(old - all) : strlen(all), z = old ? strcspn(old, "\n") : 0;
        z += old && old[z] == '\n';
        memcpy(was, all, VUC_RIGHTS);
        int n = snprintf(now, VUC_RIGHTS, "%.*s%s", (int)a, all, all + a + z);
        if (*t.issuer) n += snprintf(now + n, (size_t)(VUC_RIGHTS - n), "%s\t%s\t%s\t%s\n", t.name, t.issuer, t.client_id, t.client_secret);
        if (!old && !*t.issuer) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no provider '%s'", t.name);
        else if (n >= VUC_RIGHTS) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many providers");
        else { memcpy(c->own->permissions, now, VUC_RIGHTS); if ((rc = vuc_save(c, err, errlen))) memcpy(c->own->permissions, was, VUC_RIGHTS); }
        vuc_audit(c, "users.provider", 0, rc);
        vuc_leave(c, &l);
    }
    vsl_secret_free(was, VUC_RIGHTS); vsl_secret_free(now, VUC_RIGHTS);
    OPENSSL_cleanse(&t, sizeof t);
    return rc;
}
int vuc_provider(VucStore *c, const char *name, uint32_t at, VucProvider *o, char *err, size_t errlen) {
    VU_ERR;
    if (!c || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(o, 0, sizeof *o);
    int rc = vuc_enter(c, NULL, err, errlen);
    if (rc) return rc;
    const char *p = name ? vuc_provider_line(c, name) : c->own->permissions;
    for (; !name && at && *p; at--) { p += strcspn(p, "\n"); p += *p == '\n'; }
    if (!p || !*p) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no such provider");
    else {
        const struct { char *to; size_t room; } f[] = {{o->name, sizeof o->name}, {o->issuer, sizeof o->issuer}, {o->client_id, sizeof o->client_id}, {o->client_secret, sizeof o->client_secret}};
        for (int k = 0; k < 4; k++) { const size_t n = strcspn(p, "\t\n"); if (n < f[k].room) memcpy(f[k].to, p, n); p += n; p += *p == '\t'; }
    }
    pthread_mutex_unlock(&c->mu);
    return rc;
}

/* ================================================================ protected databases */

static int vuc_mend(const char *path, char *err, size_t errlen);
int vuc_guard(VucStore *c, const char *path, int make, char *err, size_t errlen) {
    VU_ERR;
    if (!c || !path) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    int rc = vuc_enter(c, NULL, err, errlen);
    if (rc) return rc;
    rc = vuc_mend(path, err, errlen);
    const int is = rc ? -1 : make ? 1 : vfi_protected(path, c->data);
    if (!rc && is == 1 && vfi_guard(path, c->data)) rc = VU_SYS(path);
    else if (!rc && is != 1) vfi_guard_off(path);                     /* what is wrong with the file, or that it is not there, is told by whoever opens it */
    pthread_mutex_unlock(&c->mu);
    return rc;
}
/* what belongs to a database file and is encrypted with it. Locks have no content */
static const char *const vuc_beside[] = {"", ".wal", ".db", ".hist", ".rows", ".repl", ".ckpt", ".lease", ".qvcol"};
enum { VUC_BESIDE = sizeof vuc_beside / sizeof *vuc_beside };
static char *vuc_side(const char *path, int k) { return k == VUC_BESIDE - 1 ? qv_path(path) : vu_join(path, vuc_beside[k]); }
/* With the lock of the writers. <file>.protect-go says that all new files stand beside the old ones, whole: from then on they take their places, also after a crash. Without it they mean nothing.
 * The database is encrypted first and decrypted last: whatever happens in between, other programs cannot use it, and so cannot change what is about to be replaced */
static int vuc_finish(const char *path, char *err, size_t errlen) {
    char *go = vu_join(path, ".protect-go"), *main = vu_join(path, ".protect-new");
    const int is = vu_exists(go), on = is > 0 && vfi_protected(main, NULL) == 1;
    int rc = is < 0 ? VU_SYS(go) : VU_OK;
    for (int z = 0; z < VUC_BESIDE && !rc; z++) {
        const int k = on ? z : VUC_BESIDE - 1 - z;
        char *to = vuc_side(path, k), *from = vu_join(to, ".protect-new");
        if (vu_exists(from) > 0 && (is ? v9_rename_replace(from, to) : v9_unlink(from))) rc = VU_SYS(from);
        free(to); free(from);
    }
    if (is > 0 && !rc) {
        char *d = vu_dir_of(path);
        v9_fsync_dir(d);
        if (v9_unlink(go)) rc = VU_SYS(go);
        free(d);
    }
    free(go); free(main);
    return rc;
}
static int vuc_mend(const char *path, char *err, size_t errlen) {    /* goes on with a vuc_protect that was interrupted */
    char *go = vu_join(path, ".protect-go");
    const int is = vu_exists(go);
    W5Lock l;
    int rc = VU_OK;
    free(go);
    if (is <= 0) return VU_OK;
    l.fd = l.mutex = -1;
    if (lock_writers(path, VUC_WAIT_MS, &l.mutex)) return vu_fail(err, errlen, VU_E_BUSY, "%s: it is being protected, or its protection is being taken off", path);
    rc = vuc_finish(path, err, errlen);
    w5box_unlock(&l);
    return rc;
}
int vuc_protect(VucStore *c, const char *path, int on, char *err, size_t errlen) {
    VU_ERR;
    char full[PATH_MAX], e[300], *go = NULL;
    uint8_t *key = NULL;
    W5Lock l;
    Vdb *d = NULL;
    VdbOpt o;
    if (!c || !path) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!v9_realpath(path, full)) return VU_SYS(path);
#ifdef _WIN32
    for (char *p = full; *p; p++) if (*p == '\\') *p = '/';
#endif
    const size_t n = strlen(full);
    if (n < 6 || strcmp(full + n - 5, ".vcol")) return vu_fail(err, errlen, VU_E_ARG, "%s: a database file NAME.vcol is needed", path);
    if (!(key = (uint8_t *)vsl_secret(VFI_KEY))) return vuc_nomem(err, errlen);
    int rc = vuc_enter(c, NULL, err, errlen);
    if (!rc) { memcpy(key, c->data, VFI_KEY); pthread_mutex_unlock(&c->mu); rc = vuc_mend(full, err, errlen); }
    const int is = rc ? -1 : vfi_protected(full, key);
    if (!rc && is < 0) rc = VU_SYS(path);
    if (!rc && is == 2) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: no Vcol file, or one that was protected with another file of users", path);
    if (!rc && is == on) rc = vu_fail(err, errlen, VU_E_EXISTS, on ? "%s: it is protected already" : "%s: it is not protected", path);
    if (!rc && !on && vfi_guard(full, key)) rc = VU_SYS(path);
    if (!rc && !vdb_is(full)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: only database files can be protected (a single table: vcol seal --level 3)", path);
    if (!rc && on) { char *g = dv_path(full); if (vu_exists(g) > 0) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it holds the summaries and pages of this file, with names and values that everybody could go on reading: move it away first", g); free(g); }
    memset(&o, 0, sizeof o);
    if (!rc && !(rc = vdb_open(full, &o, &d, err, errlen))) { rc = vdb_do(d, VDB_DO_CHECKPOINT, NULL, NULL, NULL, err, errlen) < 0 ? vu_classify(0, err) : VU_OK; const int r = vdb_close(d, rc ? e : err, rc ? sizeof e : errlen); if (!rc) rc = r; }
    if (!rc && !(rc = vt_take_lock(full, &l, err, errlen))) {      /* nobody changes it from here on; who reads it goes on with the old files */
        const int waits = vr_waits(full, err, errlen);
        if (vfi_protected(full, key) != is) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else has just done that", path);
        else if (waits) rc = waits < 0 ? waits : vu_fail(err, errlen, VU_E_BUSY, "%s: somebody is using it", path);
        if (!rc) rc = vuc_finish(full, err, errlen);                 /* what an earlier attempt has left */
        for (int k = 0; k < VUC_BESIDE && !rc; k++) {
            char *from = vuc_side(full, k), *to = vu_join(from, ".protect-new");
            if (vu_exists(from) > 0 && vfi_recode(from, to, key, on)) rc = VU_SYS(to);
            free(from); free(to);
        }
        go = vu_join(full, ".protect-go");
        if (!rc) {
            char *dir = vu_dir_of(full);
            v9_fsync_dir(dir);                                        /* the new names are on the disk before the marker is */
            const int fd = v9_open(go, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600);
            if (fd < 0 || v9_fsync(fd)) rc = VU_SYS(go); else v9_fsync_dir(dir);
            if (fd >= 0) v9_close_fd(fd);
            free(dir);
        }
        if (rc) { v9_unlink(go); (void)vuc_finish(full, e, sizeof e); } else rc = vuc_finish(full, err, errlen);
        if (!rc && !on) vfi_guard_off(full);
        else if (!rc && vfi_guard(full, key)) rc = VU_SYS(path);      /* before the lock goes: the history of the file is written then */
        w5box_unlock(&l);
    }
    if (!on) vfi_guard_off(full);
    if (c && !rc) vuc_audit(c, on ? "users.protect" : "users.unprotect", 0, rc);
    if (!rc && on && vcf_forget(full, VUC_WAIT_MS)) rc = errno == EBUSY ? vu_fail(err, errlen, VU_E_BUSY, "%s is protected now, but somebody reads the Config.vcol beside it, and free room in there still holds its programs as they were: vcol config tidy, as soon as nobody does", path) : VU_SYS(path);
    free(go); vsl_secret_free(key, VFI_KEY);
    return rc;
}
int vuc_change(VucStore *c, int64_t idx, const char *was, const char *password, char *err, size_t errlen) {
    VU_ERR;
    VucNow o;
    int64_t who;
    int how;
    if (!c || !was || !password || !*password) return vu_fail(err, errlen, VU_E_ARG, "the old and the new password are needed");
    int rc = vuc_now(c, idx, &o, err, errlen);
    if (!rc) rc = vuc_login(c, o.name, was, &who, &how, err, errlen);
    if (!rc && who != idx) rc = vu_fail(err, errlen, VU_E_PERM, "this account is not there any more");      /* the name went to somebody else in between */
    if (!rc && !strcmp(was, password)) rc = vu_fail(err, errlen, VU_E_ARG, "the new password is the old one");
    if (rc) return rc;
    VucSet s;
    memset(&s, 0, sizeof s);
    s.password = password; s.status = s.must_change = -1;
    return vuc_set(c, idx, &s, NULL, err, errlen);
}
int vuc_list(VucStore *c, int64_t idx, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    int some = 0;
    if (!c || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const int rc = vuc_enter(c, NULL, err, errlen);
    if (rc) return rc;
    if (idx && vuc_at(c, idx) < 0) { pthread_mutex_unlock(&c->mu); return vuc_none(idx, err, errlen); }
    vu_s(out, "[");
    for (uint32_t k = 0; k < c->n; k++) {
        const VucUser *u = c->u[k];
        const char *cut = strchr(u->oauth, ' ');
        if (idx && u->idx != idx) continue;
        vu_f(out, "%s{\"idx\":%lld,\"name\":", some++ ? "," : "", (long long)u->idx); vu_q(out, u->name);
        vu_s(out, ",\"email\":"); vu_q(out, u->email);
        vu_s(out, ",\"oauth_issuer\":"); wj_quote((const uint8_t *)u->oauth, cut ? (uint64_t)(cut - u->oauth) : 0, 1, out);
        vu_s(out, ",\"oauth_subject\":"); vu_q(out, cut ? cut + 1 : "");
        vu_s(out, ",\"net_key\":"); vu_q(out, u->net);
        vu_f(out, ",\"password\":%s,\"permissions\":", *u->hash ? "true" : "false"); vu_q(out, u->permissions);
        vu_s(out, ",\"policies\":"); vu_s(out, *u->policies ? u->policies : "{}");
        vu_f(out, ",\"status\":\"%s\",\"must_change\":%s,\"failed\":%lld", u->num[VN_STATUS] == VUC_ACTIVE ? "active" : "off", u->num[VN_CHANGE] ? "true" : "false", (long long)u->num[VN_FAILED]);
        vu_f(out, ",\"locked_until_ms\":%lld,\"created_ms\":%lld,\"changed_ms\":%lld", (long long)u->num[VN_LOCKED], (long long)u->num[VN_CREATED], (long long)u->num[VN_CHANGED]);
        vu_f(out, ",\"password_ms\":%lld,\"login_ms\":%lld}", (long long)u->num[VN_PASSWORD], (long long)u->num[VN_LOGIN]);
    }
    vu_s(out, "]");
    pthread_mutex_unlock(&c->mu);
    return VU_OK;
}
#endif
