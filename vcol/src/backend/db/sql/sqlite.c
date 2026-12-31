/* sqlite.c: a database file of SQLite as the text that `sqlite3 FILE .dump` would print, which sql.c reads then. Part of db.c.
 *
 * Written from the description of the format (sqlite.org/fileformat2.html); nothing of SQLite itself is in here, and none of it is needed. The file may come from anybody: every page is visited at most once, every
 * offset is checked, and what makes no sense ends the whole import. Changes that lie in a journal beside the file are not read: then it says so, instead of showing an old or half-written state */
typedef struct { conv_Map m; const uint8_t *p; uint64_t n; uint32_t page, use, pages; int enc; uint8_t *seen; const char *path; char *err; size_t errlen; } Sqd;
#define SQD_BAD(d, ...) vu_fail((d)->err, (d)->errlen, VU_E_CORRUPT, __VA_ARGS__)
static uint32_t sqd_be(const uint8_t *p, int w) { uint32_t v = 0; for (int k = 0; k < w; k++) v = v << 8 | p[k]; return v; }
static int sqd_is(const char *path) { char h[16]; FILE *f = v9_fopen(path, "rb"); const int is = f && fread(h, 1, 16, f) == 16 && !memcmp(h, "SQLite format 3", 16); if (f) fclose(f); return is; }
static int sqd_var(const uint8_t *p, uint64_t n, uint64_t *v) {       /* 1 to 9 bytes; 0: cut off */
    uint64_t x = 0; for (int k = 0; k < 9 && (uint64_t)k < n; k++) { if (k == 8) { *v = x << 8 | p[8]; return 9; } x = x << 7 | (p[k] & 127); if (!(p[k] & 128)) { *v = x; return k + 1; } } return 0;
}
static const uint8_t *sqd_page(Sqd *d, uint32_t no) {                 /* each only once: so no chain is endless */
    if (!no || no > d->pages || d->seen[no >> 3] >> (no & 7) & 1) { SQD_BAD(d, "%s: the database is damaged: page %u is used twice, or not there", d->path, no); return NULL; }
    d->seen[no >> 3] |= (uint8_t)(1 << (no & 7)); return d->p + (uint64_t)(no - 1) * d->page;
}
/* the bytes of a row, which may go on in other pages */
static int sqd_payload(Sqd *d, const uint8_t *pg, uint32_t at, uint64_t all, int index, WJBuf *o) {
    const uint32_t u = d->use, most = index ? (u - 12) * 64 / 255 - 23 : u - 35, least = (u - 12) * 32 / 255 - 23; uint64_t here = all; o->n = 0;
    if (all > d->n) return SQD_BAD(d, "%s: the database is damaged: a row is larger than the file", d->path);
    if (all > most) { here = least + (all - least) % (u - 4); if (here > most) here = least; }
    if (at > u || here + (all > here ? 4 : 0) > u - at) return SQD_BAD(d, "%s: the database is damaged: a row ends outside of its page", d->path);
    wjb_put(o, pg + at, here); uint32_t next = all > here ? sqd_be(pg + at + here, 4) : 0;
    while (o->n < all) { const uint8_t *q = sqd_page(d, next); if (!q) return VU_E_CORRUPT; const uint64_t k = all - o->n < u - 4 ? all - o->n : u - 4; next = sqd_be(q, 4); wjb_put(o, q + 4, k); }
    return VU_OK;
}
typedef int (*SqdRow)(void *who, int64_t id, const WJBuf *row);
static int sqd_walk(Sqd *d, uint32_t root, int deep, SqdRow row, void *who, WJBuf *b) {      /* all rows below a page, in order */
    const uint8_t *pg = sqd_page(d, root); if (!pg) return VU_E_CORRUPT;
    const uint32_t h = root == 1 ? 100 : 0; const int kind = pg[h], leaf = kind == 13 || kind == 10, index = kind == 10 || kind == 2; const uint32_t n = sqd_be(pg + h + 3, 2), list = h + (leaf ? 8 : 12); int rc = VU_OK;
    if ((!leaf && kind != 5 && kind != 2) || deep > 60 || list + 2ull * n > d->use) return SQD_BAD(d, "%s: the database is damaged: page %u is none of a table", d->path, root);
    for (uint32_t k = 0; k < n && !rc; k++) {
        uint32_t at = sqd_be(pg + list + 2 * k, 2); uint64_t all, id = 0; int l;
        if (at < list + 2 * n || at + 4 > d->use) return SQD_BAD(d, "%s: the database is damaged: page %u", d->path, root);
        if (!leaf) { if ((rc = sqd_walk(d, sqd_be(pg + at, 4), deep + 1, row, who, b)) || !index) continue; at += 4; }
        if (!(l = sqd_var(pg + at, d->use - at, &all))) return SQD_BAD(d, "%s: the database is damaged: page %u", d->path, root);
        at += (uint32_t)l; if (!index) { if (!(l = sqd_var(pg + at, d->use - at, &id))) return SQD_BAD(d, "%s: the database is damaged: page %u", d->path, root); at += (uint32_t)l; }
        if (!(rc = sqd_payload(d, pg, at, all, index, b))) rc = row(who, (int64_t)id, b);
    }
    return rc || leaf ? rc : sqd_walk(d, sqd_be(pg + h + 8, 4), deep + 1, row, who, b);
}
typedef struct { uint64_t type, n; const uint8_t *p; } SqdCell;
static int sqd_cells(Sqd *d, const WJBuf *b, SqdCell **c, uint32_t *room, uint32_t *n) {      /* the record format */
    uint64_t head, at, data; const int l = b->n ? sqd_var(b->p, b->n, &head) : 0; *n = 0; if (!l || head < (uint64_t)l || head > b->n) return SQD_BAD(d, "%s: the database is damaged: a row has no head", d->path);
    for (at = (uint64_t)l, data = head; at < head;) {
        uint64_t t, z; const int k = sqd_var(b->p + at, head - at, &t); if (!k) return SQD_BAD(d, "%s: the database is damaged: the head of a row", d->path);
        at += (uint64_t)k; static const uint8_t w[12] = {0, 1, 2, 3, 4, 6, 8, 8, 0, 0, 0, 0}; z = t < 12 ? w[t] : (t - 12) / 2;
        if (t == 10 || t == 11 || z > b->n - data) return SQD_BAD(d, "%s: the database is damaged: a value ends behind its row", d->path);
        if (*n == *room) { *room = *room ? 2 * *room : 32; *c = (SqdCell *)edit_xrealloc(*c, *room * sizeof **c); }
        (*c)[(*n)++] = (SqdCell){t, z, b->p + data}; data += z;
    }
    return VU_OK;
}
static int64_t sqd_int(const SqdCell *c) { if (c->type == 8 || c->type == 9) return c->type == 9; uint64_t v = c->n && *c->p & 128 ? UINT64_MAX : 0; for (uint64_t k = 0; k < c->n; k++) v = v << 8 | c->p[k]; return (int64_t)v; }
static int sqd_text(const Sqd *d, const uint8_t *p, uint64_t n, WJBuf *o) {      /* as UTF-8; 1: it is none */
    if (d->enc == 1) { wjb_put(o, p, n); return n && !vk()->utf8(p, n); }
    const int le = d->enc == 2; if (n & 1) return 1;
    for (uint64_t k = 0; k < n; k += 2) {
        uint32_t c = le ? (uint32_t)(p[k] | p[k + 1] << 8) : (uint32_t)(p[k] << 8 | p[k + 1]);
        if (c >= 0xD800 && c < 0xDC00 && k + 3 < n) { const uint32_t e = le ? (uint32_t)(p[k + 2] | p[k + 3] << 8) : (uint32_t)(p[k + 2] << 8 | p[k + 3]); if (e < 0xDC00 || e > 0xDFFF) return 1; c = 0x10000 + ((c - 0xD800) << 10) + (e - 0xDC00); k += 2; } else if (c >= 0xD800 && c < 0xE000) return 1;
        char u[8]; int m = 0; if (c < 0x80) u[m++] = (char)c; else if (c < 0x800) { u[m++] = (char)(0xC0 | c >> 6); u[m++] = (char)(0x80 | (c & 63)); } else if (c < 0x10000) { u[m++] = (char)(0xE0 | c >> 12); u[m++] = (char)(0x80 | (c >> 6 & 63)); u[m++] = (char)(0x80 | (c & 63)); }
        else { u[m++] = (char)(0xF0 | c >> 18); u[m++] = (char)(0x80 | (c >> 12 & 63)); u[m++] = (char)(0x80 | (c >> 6 & 63)); u[m++] = (char)(0x80 | (c & 63)); }
        wjb_put(o, u, (uint64_t)m);
    }
    return 0;
}

/* ---- CREATE TABLE, as far as it is needed to read the rows: the columns in order, which of them is the number of the row, and the key of a table without such numbers */
typedef struct { char *name, *dflt; int real, whole, alias, virtual_, key; } SqdCol;      /* real: whole numbers are shown with a point; whole: its type is INTEGER; key: its place in the primary key, from 1 */
typedef struct { SqdCol *c; uint32_t n; int bare; } SqdTab;           /* bare: WITHOUT ROWID */
typedef struct { const char *p, *at; size_t n; int quoted; } SqdTok;
static int sqd_next(SqdTok *t) {                                      /* 0: the end */
    const char *p = t->p;
    for (;;) { while (isspace((uint8_t)*p)) p++; if (p[0] == '-' && p[1] == '-') { while (*p && *p != '\n') p++; } else if (p[0] == '/' && p[1] == '*') { const char *e = strstr(p + 2, "*/"); p = e ? e + 2 : p + strlen(p); } else break; }
    t->at = p; t->quoted = 0; if (!*p) { t->p = p; t->n = 0; return 0; }
    if (*p == '"' || *p == '\'' || *p == '`' || *p == '[') { const char q = *p == '[' ? ']' : *p; t->quoted = 1; for (p++; *p; p++) if (*p == q) { if (q != ']' && p[1] == q) p++; else { p++; break; } } }
    else if (isalnum((uint8_t)*p) || *p == '_' || *p == '$' || (uint8_t)*p >= 128 || (*p == '.' && isdigit((uint8_t)p[1]))) { while (isalnum((uint8_t)*p) || *p == '_' || *p == '$' || *p == '.' || (uint8_t)*p >= 128) p++; } else p++;
    t->n = (size_t)(p - t->at); t->p = p; return 1;
}
static int sqd_word(const SqdTok *t, const char *w) { return !t->quoted && strlen(w) == t->n && !strncasecmp(t->at, w, t->n); }
static char *sqd_name(const SqdTok *t) {
    if (!t->quoted) return vu_dup(t->at, t->n);
    char *o = (char *)edit_xmalloc(t->n + 1); size_t m = 0; const char q = *t->at == '[' ? ']' : *t->at; for (size_t k = 1; k < t->n; k++) { if (t->at[k] == q) { if (k + 1 >= t->n) break; if (q != ']') k++; } o[m++] = t->at[k]; } o[m] = 0; return o;
}
static void sqd_past(SqdTok *t) { for (int deep = 1; deep && sqd_next(t);) if (!t->quoted) { if (*t->at == '(') deep++; else if (*t->at == ')') deep--; } }      /* behind the bracket that is open */
static void sqd_tab_free(SqdTab *t) { for (uint32_t k = 0; k < t->n; k++) { free(t->c[k].name); free(t->c[k].dflt); } free(t->c); memset(t, 0, sizeof *t); }
static void sqd_keys(SqdTab *t, SqdTok *k) {                          /* PRIMARY KEY ( was read */
    int no = 0, more = 1; uint32_t one = 0;
    while (more && sqd_next(k)) {
        char *name = sqd_name(k); for (uint32_t c = 0; c < t->n; c++) if (!strcasecmp(t->c[c].name, name)) { if (!t->c[c].key) t->c[c].key = ++no; one = c; break; }
        free(name); more = 0; while (sqd_next(k)) { if (sqd_word(k, "(")) sqd_past(k); else if (sqd_word(k, ",")) { more = 1; break; } else if (sqd_word(k, ")")) break; }
    }
    if (no == 1 && t->c[one].whole) t->c[one].alias = 1;
}
static int sqd_table(const char *sql, SqdTab *t) {                    /* 0: it cannot be read */
    SqdTok k = {sql, sql, 0, 0}; memset(t, 0, sizeof *t); uint32_t room = 0;
    while (sqd_next(&k) && !sqd_word(&k, "(")) {}
    if (!k.n) return 0;
    for (int more = 1; more;) {
        if (!sqd_next(&k)) return 0;
        if (!k.quoted && (sqd_word(&k, "constraint") || sqd_word(&k, "primary") || sqd_word(&k, "unique") || sqd_word(&k, "check") || sqd_word(&k, "foreign"))) {
            int key = 0; do { if (sqd_word(&k, "primary")) key = 1; else if (sqd_word(&k, "(")) { if (key) sqd_keys(t, &k); else sqd_past(&k); key = 0; } else if (sqd_word(&k, ",")) break; else if (sqd_word(&k, ")")) { more = 0; break; } } while (sqd_next(&k));
            if (!k.n) return 0;
            continue;
        }
        if (t->n == room) { room = room ? 2 * room : 16; t->c = (SqdCol *)edit_xrealloc(t->c, room * sizeof *t->c); }
        SqdCol *c = &t->c[t->n++]; memset(c, 0, sizeof *c); c->name = sqd_name(&k); WJBuf type = {NULL, 0, 0}; int typing = 1;
        for (;;) {
            if (!sqd_next(&k)) { free(type.p); return 0; }
            if (sqd_word(&k, ",")) break;
            if (sqd_word(&k, ")")) { more = 0; break; }
            if (sqd_word(&k, "(")) { sqd_past(&k); continue; }
            if (sqd_word(&k, "default")) {
                typing = 0; if (!sqd_next(&k)) break;
                const char *from = k.at; if (sqd_word(&k, "(")) { sqd_past(&k); } else if (*k.at == '-' || *k.at == '+') sqd_next(&k); else if (k.n == 1 && (*k.at == 'x' || *k.at == 'X') && *k.p == '\'') sqd_next(&k);
                free(c->dflt); c->dflt = vu_dup(from, (size_t)(k.p - from)); continue;
            }
            if (sqd_word(&k, "generated") || sqd_word(&k, "as")) { typing = 0; if (sqd_word(&k, "as") || !c->virtual_) c->virtual_ = 1; continue; }
            if (sqd_word(&k, "stored")) { if (c->virtual_) c->virtual_ = 0; continue; }
            if (sqd_word(&k, "primary")) {
                typing = 0; SqdTok l = k; int down = 0; if (sqd_next(&l)) { SqdTok z = l; if (sqd_next(&z) && sqd_word(&z, "desc")) down = 1; }
                c->key = 1; if (type.n == 7 && !strncasecmp((const char *)type.p, "integer", 7)) c->alias = !down;
                continue;
            }
            if (sqd_word(&k, "constraint") || sqd_word(&k, "not") || sqd_word(&k, "null") || sqd_word(&k, "unique") || sqd_word(&k, "check") || sqd_word(&k, "references") || sqd_word(&k, "collate")) typing = 0;
            if (typing) { if (type.n) vu_s(&type, " "); wjb_put(&type, k.at, k.n); }
        }
        c->whole = type.n == 7 && !strncasecmp((const char *)type.p, "integer", 7); for (uint64_t z = 0; z < type.n; z++) type.p[z] = (uint8_t)toupper(type.p[z]);
        wjb_put(&type, "", 1); const char *y = (const char *)type.p; c->real = !strstr(y, "INT") && !strstr(y, "CHAR") && !strstr(y, "CLOB") && !strstr(y, "TEXT") && !strstr(y, "BLOB") && (strstr(y, "REAL") || strstr(y, "FLOA") || strstr(y, "DOUB")); free(type.p);
    }
    while (sqd_next(&k)) if (sqd_word(&k, "without")) t->bare = 1;
    if (t->bare) for (uint32_t c = 0; c < t->n; c++) t->c[c].alias = 0;
    return t->n > 0;
}

/* ---- the text */
typedef struct { Sqd *d; FILE *f; const char *name; const SqdTab *t; uint32_t *as, nas; WJBuf head, row; SqdCell *c; uint32_t room; } SqdOut;
static void sqd_quote(const char *s, WJBuf *o) { vu_s(o, "\""); for (; *s; s++) { if (*s == '"') vu_s(o, "\""); wjb_put(o, s, 1); } vu_s(o, "\""); }
static void sqd_hex(const uint8_t *p, uint64_t n, WJBuf *o) { static const char h[] = "0123456789abcdef"; vu_s(o, "X'"); for (uint64_t k = 0; k < n; k++) { const char z[2] = {h[p[k] >> 4], h[p[k] & 15]}; wjb_put(o, z, 2); } vu_s(o, "'"); }
static int sqd_say(void *who, int64_t id, const WJBuf *row) {
    SqdOut *s = (SqdOut *)who; Sqd *d = s->d; WJBuf *o = &s->row; uint32_t n; int rc = sqd_cells(d, row, &s->c, &s->room, &n); if (rc) return rc;
    o->n = 0; wjb_put(o, s->head.p, s->head.n);
    for (uint32_t k = 0; k < s->nas; k++) {
        const SqdCol *c = &s->t->c[s->as[k]]; const SqdCell *v = &s->c[k]; if (k) vu_s(o, ",");
        if (k >= n) { vu_s(o, c->dflt ? c->dflt : "NULL"); continue; }      /* the column came later than this row */
        if (c->alias && !v->type) vu_f(o, "%lld", (long long)id);
        else if (!v->type) vu_s(o, "NULL");
        else if (v->type < 7 || v->type == 8 || v->type == 9) vu_f(o, c->real ? "%lld.0" : "%lld", (long long)sqd_int(v));
        else if (v->type == 7) {
            uint64_t b = (uint64_t)sqd_int(v); double x; memcpy(&x, &b, 8); char t[40];
            if (isnan(x)) vu_s(o, "NULL"); else if (isinf(x)) vu_s(o, x < 0 ? "-9.0e+999" : "9.0e+999"); else { snprintf(t, sizeof t, "%.17g", x); vu_s(o, t); if (!strpbrk(t, ".e")) vu_s(o, ".0"); }
        } else if (!(v->type & 1)) sqd_hex(v->p, v->n, o);
        else {
            WJBuf t = {NULL, 0, 0}; const int odd = sqd_text(d, v->p, v->n, &t) || (t.n && memchr(t.p, 0, (size_t)t.n));
            if (odd) sqd_hex(v->p, v->n, o); else { vu_s(o, "'"); for (uint64_t a = 0; a < t.n;) { const uint8_t *q = (const uint8_t *)memchr(t.p + a, '\'', (size_t)(t.n - a)); const uint64_t e = q ? (uint64_t)(q - t.p) + 1 : t.n; wjb_put(o, t.p + a, e - a); if (q) vu_s(o, "'"); a = e; } vu_s(o, "'"); }
            free(t.p);
        }
    }
    vu_s(o, ");\n"); return fwrite(o->p, 1, (size_t)o->n, s->f) == o->n ? VU_OK : vu_fail(d->err, d->errlen, VU_E_FULL, "there is no room on the disk for the import");
}
typedef struct { char *type, *name, *sql; uint32_t root; } SqdThing;
typedef struct { Sqd *d; SqdThing *t; uint32_t n, room; SqdCell *c; uint32_t rc; } SqdList;
static int sqd_thing(void *who, int64_t id, const WJBuf *row) {
    SqdList *l = (SqdList *)who; uint32_t n; int rc = sqd_cells(l->d, row, &l->c, &l->rc, &n); (void)id; if (rc) return rc;
    if (n < 5 || l->n > 200000) return SQD_BAD(l->d, "%s: the database is damaged: its list of tables", l->d->path);
    if (l->n == l->room) { l->room = l->room ? 2 * l->room : 32; l->t = (SqdThing *)edit_xrealloc(l->t, l->room * sizeof *l->t); }
    char *s[3]; const int at[3] = {0, 1, 4};
    for (int k = 0; k < 3; k++) { const SqdCell *c = &l->c[at[k]]; WJBuf t = {NULL, 0, 0}; if (c->type >= 13 && c->type & 1 && sqd_text(l->d, c->p, c->n, &t)) { free(t.p); for (int z = 0; z < k; z++) free(s[z]); return SQD_BAD(l->d, "%s: a name in it is no text", l->d->path); } wjb_put(&t, "", 1); s[k] = (char *)t.p; }
    l->t[l->n++] = (SqdThing){s[0], s[1], s[2], l->c[3].type ? (uint32_t)sqd_int(&l->c[3]) : 0}; return VU_OK;
}
static int sqd_beside(const char *path, const char *end) { char *p = vu_join(path, end); V9Stat st; const int is = !v9_stat(p, &st) && st.st_size > 0; free(p); return is; }
static int sqd_dump(const char *path, const char *out, char *err, size_t errlen) {
    Sqd d; memset(&d, 0, sizeof d); d.path = path; d.err = err; d.errlen = errlen; if (map(path, &d.m, err, errlen)) return VU_E_IO;
    const uint8_t *p = d.p = d.m.p; d.n = d.m.n; SqdList l = {&d, NULL, 0, 0, NULL, 0}; WJBuf b = {NULL, 0, 0}; FILE *f = NULL; int rc = VU_OK;
    d.page = d.n >= 512 ? sqd_be(p + 16, 2) : 0; if (d.page == 1) d.page = 65536;
    if (d.n < 512 || memcmp(p, "SQLite format 3", 16) || d.page < 512 || (d.page & (d.page - 1)) || p[20] > d.page - 480) rc = SQD_BAD(&d, "%s: this is no database of SQLite that can be read. One that is encrypted is opened with its own program", path);
    else if (sqd_beside(path, "-wal") || sqd_beside(path, "-journal")) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: a program has it open, or was killed: changes lie beside it (-wal or -journal). Close that program, or open and close the file once with it, then try again", path);
    else {
        d.use = d.page - p[20]; d.pages = d.n / d.page > UINT32_MAX - 1 ? UINT32_MAX - 1 : (uint32_t)(d.n / d.page); d.enc = (int)sqd_be(p + 56, 4); if (!d.enc) d.enc = 1;
        d.seen = (uint8_t *)edit_xcalloc((size_t)(d.pages >> 3) + 1); if (d.enc > 3 || !d.pages) rc = SQD_BAD(&d, "%s: the database is damaged: its first page", path);
    }
    if (!rc) rc = sqd_walk(&d, 1, 0, sqd_thing, &l, &b);
    if (!rc && !(f = v9_fopen(out, "wb"))) rc = VU_SYS(out);
    if (!rc) fputs("PRAGMA foreign_keys=OFF;\nBEGIN TRANSACTION;\n", f);
    for (int pass = 0; pass < 2 && !rc; pass++) for (uint32_t k = 0; k < l.n && !rc; k++) {      /* the tables first, then what stands on them */
        const SqdThing *t = &l.t[k]; if (strcmp(t->type, "table") ? !pass : pass) continue;
        if (!strncmp(t->name, "sqlite_", 7) || !*t->sql) continue;    /* its own lists */
        fputs(t->sql, f); fputs(";\n", f); if (pass || !t->root) continue;      /* 0: a virtual table keeps its rows in others */
        SqdTab c; SqdOut s; memset(&s, 0, sizeof s);
        if (!sqd_table(t->sql, &c)) { sqd_tab_free(&c); rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: how table '%s' was made cannot be read", path, t->name); break; }
        s.d = &d; s.f = f; s.name = t->name; s.t = &c; s.as = (uint32_t *)edit_xmalloc((c.n + 1ull) * 4);
        if (c.bare) for (int no = 1; no <= (int)c.n; no++) for (uint32_t z = 0; z < c.n; z++) if (c.c[z].key == no && !c.c[z].virtual_) s.as[s.nas++] = z;      /* its key stands in front */
        for (uint32_t z = 0; z < c.n; z++) if (!c.c[z].virtual_ && !(c.bare && c.c[z].key)) s.as[s.nas++] = z;
        vu_s(&s.head, "INSERT INTO "); sqd_quote(t->name, &s.head); for (uint32_t z = 0; z < s.nas; z++) { vu_s(&s.head, z ? "," : "("); sqd_quote(c.c[s.as[z]].name, &s.head); } vu_s(&s.head, ") VALUES(");
        rc = sqd_walk(&d, t->root, 0, sqd_say, &s, &b);
        free(s.as); free(s.c); free(s.head.p); free(s.row.p); sqd_tab_free(&c);
    }
    if (!rc) fputs("COMMIT;\n", f);
    if (f && (ferror(f) | fclose(f)) && !rc) rc = vu_fail(err, errlen, VU_E_FULL, "there is no room on the disk for the import");
    for (uint32_t k = 0; k < l.n; k++) { free(l.t[k].type); free(l.t[k].name); free(l.t[k].sql); }
    free(l.t); free(l.c); free(b.p); free(d.seen); conv_unmap(&d.m); return rc;
}
