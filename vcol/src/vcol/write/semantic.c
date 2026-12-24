/* write/semantic.c: addresses, emails, phone numbers: strings with a structure. Part of vcol.c, which includes it. */

/* ---------------------------------------------------------------- structured strings: HST5, URL5, EML5, PHN5 */

static inline void sem_put_uleb(W5Buf *b, uint32_t v) {
    do {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if (v) byte |= 0x80u;
        w5buf_u8(b, byte);
    } while (v);
}
static inline int sem_get_uleb(const uint8_t *p, uint64_t len, uint64_t *at, uint32_t *out) {
    uint32_t v = 0, shift = 0;
    for (;;) {
        if (*at >= len || shift > 28) return -1;
        uint8_t byte = p[(*at)++];
        v |= (uint32_t)(byte & 0x7Fu) << shift;
        if (!(byte & 0x80u)) { *out = v; return 0; }
        shift += 7;
    }
}
static inline void sem_put_str(W5Buf *b, const char *s, uint32_t n) {
    sem_put_uleb(b, n);
    if (n) w5buf_put(b, s, n);
}
static inline int sem_get_str(const uint8_t *p, uint64_t len, uint64_t *at, const char **s, uint32_t *n) {
    uint32_t sl = 0;
    if (sem_get_uleb(p, len, at, &sl) || *at + sl > len) return -1;
    *s = (const char *)(p + *at);
    *n = sl;
    *at += sl;
    return 0;
}

typedef struct { char *s; uint32_t n; } SemStr;
typedef struct { uint32_t suffix_id; char *name; uint32_t n; } HstDom;
typedef struct { uint32_t parent_id; char *name; uint32_t n; } HstSub;
typedef struct { uint8_t type; uint32_t domain_id, leaf_sub_id; char *raw; uint32_t raw_n; } HstHost;

enum { HST_DOMAIN = 0, HST_IPV4 = 1, HST_IPV6 = 2, HST_LOCALHOST = 3, HST_NONE = 4 };

typedef struct {
    SemStr *suffixes; uint32_t nsuf, capsuf;
    HstDom *domains;  uint32_t ndom, capdom;
    HstSub *subs;     uint32_t nsub, capsub;
    HstHost *hosts;   uint32_t nhost, caphost;
    /* write-time hash maps for O(1) dedup (only allocated during build) */
    int32_t *suf_ht;  uint32_t suf_hm;
    int32_t *dom_ht;  uint32_t dom_hm;
    int32_t *sub_ht;  uint32_t sub_hm;
    int32_t *host_ht; uint32_t host_hm;
} Hst5;

static inline uint32_t sem_fnv(const void *p, uint32_t n, uint32_t seed) {
    const uint8_t *b = (const uint8_t *)p;
    uint32_t h = 2166136261u ^ seed;
    for (uint32_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}
static inline void hst5_free(Hst5 *r) {
    if (!r) return;
    for (uint32_t i = 0; i < r->nsuf; i++) free(r->suffixes[i].s);
    for (uint32_t i = 0; i < r->ndom; i++) free(r->domains[i].name);
    for (uint32_t i = 0; i < r->nsub; i++) free(r->subs[i].name);
    for (uint32_t i = 0; i < r->nhost; i++) free(r->hosts[i].raw);
    free(r->suffixes); free(r->domains); free(r->subs); free(r->hosts);
    free(r->suf_ht); free(r->dom_ht); free(r->sub_ht); free(r->host_ht);
    memset(r, 0, sizeof *r);
}
static inline char *sem_dup(const char *s, uint32_t n) {
    char *o = (char *)w5_alloc((size_t)n + 1);
    if (n) memcpy(o, s, n);
    o[n] = 0;
    return o;
}
static inline int sem_str_eq_ci(const char *a, uint32_t an, const char *b, uint32_t bn) {
    if (an != bn) return 0;
    for (uint32_t i = 0; i < an; i++) {
        uint8_t ca = (uint8_t)a[i], cb = (uint8_t)b[i];
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
    }
    return 1;
}

static inline uint32_t hst5_add_suffix(Hst5 *r, const char *s, uint32_t n) {
    if (!r->suf_ht || (r->nsuf + 1) * 2 > r->suf_hm) {
        uint32_t nm = r->suf_hm ? r->suf_hm * 2 : 64;
        free(r->suf_ht); r->suf_ht = (int32_t *)w5_alloc(nm * 4);
        memset(r->suf_ht, -1, nm * 4); r->suf_hm = nm;
        for (uint32_t i = 0; i < r->nsuf; i++) {
            uint32_t p = sem_fnv(r->suffixes[i].s, r->suffixes[i].n, 1) & (nm - 1);
            while (r->suf_ht[p] >= 0) p = (p + 1) & (nm - 1);
            r->suf_ht[p] = (int32_t)i;
        }
    }
    uint32_t p = sem_fnv(s, n, 1) & (r->suf_hm - 1);
    while (r->suf_ht[p] >= 0) {
        uint32_t id = (uint32_t)r->suf_ht[p];
        if (r->suffixes[id].n == n && (!n || !memcmp(r->suffixes[id].s, s, n))) return id;
        p = (p + 1) & (r->suf_hm - 1);
    }
    if (r->nsuf == r->capsuf) { r->capsuf = r->capsuf ? r->capsuf * 2 : 32; r->suffixes = (SemStr *)w5_realloc(r->suffixes, r->capsuf * sizeof *r->suffixes); }
    uint32_t id = r->nsuf++;
    r->suffixes[id].s = sem_dup(s, n); r->suffixes[id].n = n;
    r->suf_ht[p] = (int32_t)id;
    return id;
}

static inline uint32_t hst5_add_domain(Hst5 *r, uint32_t suffix_id, const char *s, uint32_t n) {
    if (!r->dom_ht || (r->ndom + 1) * 2 > r->dom_hm) {
        uint32_t nm = r->dom_hm ? r->dom_hm * 2 : 64;
        free(r->dom_ht); r->dom_ht = (int32_t *)w5_alloc(nm * 4);
        memset(r->dom_ht, -1, nm * 4); r->dom_hm = nm;
        for (uint32_t i = 0; i < r->ndom; i++) {
            uint32_t p = sem_fnv(r->domains[i].name, r->domains[i].n, r->domains[i].suffix_id ^ 0x9e3779b9u) & (nm - 1);
            while (r->dom_ht[p] >= 0) p = (p + 1) & (nm - 1);
            r->dom_ht[p] = (int32_t)i;
        }
    }
    uint32_t p = sem_fnv(s, n, suffix_id ^ 0x9e3779b9u) & (r->dom_hm - 1);
    while (r->dom_ht[p] >= 0) {
        uint32_t id = (uint32_t)r->dom_ht[p];
        if (r->domains[id].suffix_id == suffix_id && r->domains[id].n == n && (!n || !memcmp(r->domains[id].name, s, n))) return id;
        p = (p + 1) & (r->dom_hm - 1);
    }
    if (r->ndom == r->capdom) { r->capdom = r->capdom ? r->capdom * 2 : 32; r->domains = (HstDom *)w5_realloc(r->domains, r->capdom * sizeof *r->domains); }
    uint32_t id = r->ndom++;
    r->domains[id].suffix_id = suffix_id; r->domains[id].name = sem_dup(s, n); r->domains[id].n = n;
    r->dom_ht[p] = (int32_t)id;
    return id;
}

static inline uint32_t hst5_add_sub(Hst5 *r, uint32_t parent_id, const char *s, uint32_t n) {
    if (!r->sub_ht || (r->nsub + 1) * 2 > r->sub_hm) {
        uint32_t nm = r->sub_hm ? r->sub_hm * 2 : 64;
        free(r->sub_ht); r->sub_ht = (int32_t *)w5_alloc(nm * 4);
        memset(r->sub_ht, -1, nm * 4); r->sub_hm = nm;
        for (uint32_t i = 0; i < r->nsub; i++) {
            uint32_t p = sem_fnv(r->subs[i].name, r->subs[i].n, r->subs[i].parent_id ^ 0x517cc1b7u) & (nm - 1);
            while (r->sub_ht[p] >= 0) p = (p + 1) & (nm - 1);
            r->sub_ht[p] = (int32_t)i;
        }
    }
    uint32_t p = sem_fnv(s, n, parent_id ^ 0x517cc1b7u) & (r->sub_hm - 1);
    while (r->sub_ht[p] >= 0) {
        uint32_t id = (uint32_t)r->sub_ht[p];
        if (r->subs[id].parent_id == parent_id && r->subs[id].n == n && (!n || !memcmp(r->subs[id].name, s, n))) return id;
        p = (p + 1) & (r->sub_hm - 1);
    }
    if (r->nsub == r->capsub) { r->capsub = r->capsub ? r->capsub * 2 : 32; r->subs = (HstSub *)w5_realloc(r->subs, r->capsub * sizeof *r->subs); }
    uint32_t id = r->nsub++;
    r->subs[id].parent_id = parent_id; r->subs[id].name = sem_dup(s, n); r->subs[id].n = n;
    r->sub_ht[p] = (int32_t)id;
    return id;
}

static inline uint32_t hst5_hash_host(uint8_t type, uint32_t dom, uint32_t leaf, const char *raw, uint32_t raw_n) {
    uint32_t h = (uint32_t)type * 2654435761u ^ dom * 2246822519u ^ leaf * 3266489917u;
    if (raw_n) h ^= sem_fnv(raw, raw_n, 7);
    return h;
}
static inline uint32_t hst5_add_host_raw(Hst5 *r, uint8_t type, uint32_t dom, uint32_t leaf, const char *raw, uint32_t raw_n) {
    if (!r->host_ht || (r->nhost + 1) * 2 > r->host_hm) {
        uint32_t nm = r->host_hm ? r->host_hm * 2 : 64;
        free(r->host_ht); r->host_ht = (int32_t *)w5_alloc(nm * 4);
        memset(r->host_ht, -1, nm * 4); r->host_hm = nm;
        for (uint32_t i = 0; i < r->nhost; i++) {
            HstHost *hh = &r->hosts[i];
            uint32_t p = hst5_hash_host(hh->type, hh->domain_id, hh->leaf_sub_id, hh->raw, hh->raw_n) & (nm - 1);
            while (r->host_ht[p] >= 0) p = (p + 1) & (nm - 1);
            r->host_ht[p] = (int32_t)i;
        }
    }
    uint32_t p = hst5_hash_host(type, dom, leaf, raw, raw_n) & (r->host_hm - 1);
    while (r->host_ht[p] >= 0) {
        uint32_t id = (uint32_t)r->host_ht[p];
        HstHost *hh = &r->hosts[id];
        if (hh->type == type && hh->domain_id == dom && hh->leaf_sub_id == leaf && hh->raw_n == raw_n && (!raw_n || !memcmp(hh->raw, raw, raw_n))) return id;
        p = (p + 1) & (r->host_hm - 1);
    }
    if (r->nhost == r->caphost) { r->caphost = r->caphost ? r->caphost * 2 : 32; r->hosts = (HstHost *)w5_realloc(r->hosts, r->caphost * sizeof *r->hosts); }
    uint32_t id = r->nhost++;
    r->hosts[id].type = type; r->hosts[id].domain_id = dom; r->hosts[id].leaf_sub_id = leaf;
    r->hosts[id].raw = raw_n ? sem_dup(raw, raw_n) : NULL; r->hosts[id].raw_n = raw_n;
    r->host_ht[p] = (int32_t)id;
    return id;
}

static inline int sem_is_ipv4(const char *s, uint32_t n) {
    if (!n) return 0;
    int dots = 0, dcount = 0, val = 0;
    for (uint32_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '.') { if (!dcount || val > 255) return 0; dots++; dcount = 0; val = 0; }
        else if (c >= '0' && c <= '9') { val = val * 10 + (c - '0'); dcount++; if (dcount > 3 || val > 255) return 0; }
        else return 0;
    }
    return dots == 3 && dcount > 0 && val <= 255;
}
static inline int sem_is_ipv6(const char *s, uint32_t n) {
    if (n < 2) return 0;
    int has_colon = 0;
    for (uint32_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == ':') has_colon = 1;
        else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == '.')) return 0;
    }
    return has_colon;
}
/* Common multi-label public suffixes (PSL subset) */
static inline int sem_psl_match(const char *host, uint32_t n, uint32_t *suf_start) {
    static const char *const psl[] = {
        "pvt.k12.ma.us", "co.uk", "org.uk", "ac.uk", "gov.uk", "com.au", "edu.au", "net.au", "org.au",
        "co.jp", "ne.jp", "or.jp", "ac.jp", "go.jp", "co.in", "gov.in", "nic.in", "ac.in", "net.in", "org.in",
        "com.br", "org.br", "co.nz", "com.cn", "edu.cn", "gov.cn", "co.kr", "com.mx", "co.za", "com.sg",
        "com.hk", "com.id", "com.tr", "com.ar", "com.tw", "co.il", "com.pl", "com.ua", "com.vn", "co.th"
    };
    for (size_t i = 0; i < sizeof(psl) / sizeof(psl[0]); i++) {
        uint32_t pl = (uint32_t)strlen(psl[i]);
        if (n > pl + 1 && host[n - pl - 1] == '.' && sem_str_eq_ci(host + n - pl, pl, psl[i], pl)) {
            *suf_start = n - pl;
            return 1;
        }
    }
    /* fallback: last dot-separated label */
    for (uint32_t i = n; i-- > 0;) {
        if (host[i] == '.' && i + 1 < n) { *suf_start = i + 1; return 1; }
    }
    return 0;
}

static inline uint32_t hst5_add_host(Hst5 *r, const char *host, uint32_t n) {
    if (!n) return hst5_add_host_raw(r, HST_NONE, UINT32_MAX, UINT32_MAX, NULL, 0);
    if (sem_str_eq_ci(host, n, "localhost", 9)) return hst5_add_host_raw(r, HST_LOCALHOST, UINT32_MAX, UINT32_MAX, host, n);
    if (sem_is_ipv4(host, n)) return hst5_add_host_raw(r, HST_IPV4, UINT32_MAX, UINT32_MAX, host, n);
    if (sem_is_ipv6(host, n)) return hst5_add_host_raw(r, HST_IPV6, UINT32_MAX, UINT32_MAX, host, n);
    uint32_t suf_start = 0;
    if (!sem_psl_match(host, n, &suf_start) || suf_start < 2) {
        return hst5_add_host_raw(r, HST_NONE, UINT32_MAX, UINT32_MAX, host, n);
    }
    /* host[suf_start .. n) is the public suffix; preceding dot is at suf_start - 1 */
    uint32_t dom_end = suf_start - 1;
    uint32_t dom_start = dom_end;
    while (dom_start > 0 && host[dom_start - 1] != '.') dom_start--;
    if (dom_start == dom_end) return hst5_add_host_raw(r, HST_NONE, UINT32_MAX, UINT32_MAX, host, n);
    uint32_t sid = hst5_add_suffix(r, host + suf_start, n - suf_start);
    uint32_t did = hst5_add_domain(r, sid, host + dom_start, dom_end - dom_start);
    uint32_t leaf = UINT32_MAX;
    if (dom_start > 1) {
        /* split host[0 .. dom_start - 1) right-to-left into subdomain trie */
        uint32_t end = dom_start - 1;
        while (end > 0) {
            uint32_t st = end;
            while (st > 0 && host[st - 1] != '.') st--;
            leaf = hst5_add_sub(r, leaf, host + st, end - st);
            if (st == 0) break;
            end = st - 1;
        }
    }
    return hst5_add_host_raw(r, HST_DOMAIN, did, leaf, NULL, 0);
}

static inline void hst5_write(const Hst5 *r, W5Buf *b) {
    w5buf_put(b, "HST5", 4);
    sem_put_uleb(b, r->nsuf);
    for (uint32_t i = 0; i < r->nsuf; i++) sem_put_str(b, r->suffixes[i].s, r->suffixes[i].n);
    sem_put_uleb(b, r->ndom);
    for (uint32_t i = 0; i < r->ndom; i++) { sem_put_uleb(b, r->domains[i].suffix_id); sem_put_str(b, r->domains[i].name, r->domains[i].n); }
    sem_put_uleb(b, r->nsub);
    for (uint32_t i = 0; i < r->nsub; i++) { sem_put_uleb(b, r->subs[i].parent_id); sem_put_str(b, r->subs[i].name, r->subs[i].n); }
    sem_put_uleb(b, r->nhost);
    for (uint32_t i = 0; i < r->nhost; i++) {
        const HstHost *h = &r->hosts[i];
        w5buf_u8(b, h->type);
        if (h->type == HST_DOMAIN) {
            sem_put_uleb(b, h->domain_id);
            sem_put_uleb(b, h->leaf_sub_id);
        } else if (h->type != HST_NONE) {
            sem_put_str(b, h->raw, h->raw_n);
        }
    }
}
static inline int hst5_read(const uint8_t *p, uint64_t len, uint64_t *at, Hst5 *r) {
    memset(r, 0, sizeof *r);
    if (*at + 4 > len || memcmp(p + *at, "HST5", 4)) return -1;
    *at += 4;
    if (sem_get_uleb(p, len, at, &r->nsuf)) return -1;
    if (r->nsuf) {
        if (r->nsuf > len - *at) { r->nsuf = 0; hst5_free(r); return -1; }
        r->suffixes = (SemStr *)w5_zalloc(r->nsuf * sizeof *r->suffixes);
        for (uint32_t i = 0; i < r->nsuf; i++) {
            const char *s; uint32_t sn;
            if (sem_get_str(p, len, at, &s, &sn)) { hst5_free(r); return -1; }
            r->suffixes[i].s = sem_dup(s, sn); r->suffixes[i].n = sn;
        }
    }
    if (sem_get_uleb(p, len, at, &r->ndom)) { hst5_free(r); return -1; }
    if (r->ndom) {
        if (r->ndom > len - *at) { r->ndom = 0; hst5_free(r); return -1; }
        r->domains = (HstDom *)w5_zalloc(r->ndom * sizeof *r->domains);
        for (uint32_t i = 0; i < r->ndom; i++) {
            uint32_t sid, sn; const char *s;
            if (sem_get_uleb(p, len, at, &sid) || sid >= r->nsuf || sem_get_str(p, len, at, &s, &sn)) { hst5_free(r); return -1; }
            r->domains[i].suffix_id = sid; r->domains[i].name = sem_dup(s, sn); r->domains[i].n = sn;
        }
    }
    if (sem_get_uleb(p, len, at, &r->nsub)) { hst5_free(r); return -1; }
    if (r->nsub) {
        if (r->nsub > len - *at) { r->nsub = 0; hst5_free(r); return -1; }
        r->subs = (HstSub *)w5_zalloc(r->nsub * sizeof *r->subs);
        for (uint32_t i = 0; i < r->nsub; i++) {
            uint32_t pid, sn; const char *s;
            if (sem_get_uleb(p, len, at, &pid) || (pid != UINT32_MAX && pid >= r->nsub) || sem_get_str(p, len, at, &s, &sn)) { hst5_free(r); return -1; }
            r->subs[i].parent_id = pid; r->subs[i].name = sem_dup(s, sn); r->subs[i].n = sn;
        }
    }
    if (sem_get_uleb(p, len, at, &r->nhost)) { hst5_free(r); return -1; }
    if (r->nhost) {
        if (r->nhost > len - *at) { r->nhost = 0; hst5_free(r); return -1; }
        r->hosts = (HstHost *)w5_zalloc(r->nhost * sizeof *r->hosts);
        for (uint32_t i = 0; i < r->nhost; i++) {
            if (*at >= len) { hst5_free(r); return -1; }
            uint8_t t = p[(*at)++];
            r->hosts[i].type = t;
            r->hosts[i].domain_id = UINT32_MAX;
            r->hosts[i].leaf_sub_id = UINT32_MAX;
            if (t == HST_DOMAIN) {
                uint32_t did, lid;
                if (sem_get_uleb(p, len, at, &did) || did >= r->ndom || sem_get_uleb(p, len, at, &lid) || (lid != UINT32_MAX && lid >= r->nsub)) { hst5_free(r); return -1; }
                r->hosts[i].domain_id = did; r->hosts[i].leaf_sub_id = lid;
            } else if (t == HST_IPV4 || t == HST_IPV6 || t == HST_LOCALHOST) {
                const char *s; uint32_t sn;
                if (sem_get_str(p, len, at, &s, &sn)) { hst5_free(r); return -1; }
                r->hosts[i].raw = sem_dup(s, sn); r->hosts[i].raw_n = sn;
            } else if (t == HST_NONE) {
                /* no raw payload stored for empty HST_NONE host */
                r->hosts[i].raw = NULL; r->hosts[i].raw_n = 0;
            } else { hst5_free(r); return -1; }
        }
    }
    return 0;
}
static inline int hst5_reconstruct(const Hst5 *r, uint32_t host_id, W5Buf *out) {
    if (host_id >= r->nhost) return -1;
    const HstHost *h = &r->hosts[host_id];
    if (h->type != HST_DOMAIN) {
        if (h->raw_n) w5buf_put(out, h->raw, h->raw_n);
        return 0;
    }
    uint32_t cur = h->leaf_sub_id, steps = 0;
    while (cur != UINT32_MAX) {
        if (cur >= r->nsub || steps++ > r->nsub) return -1;
        w5buf_put(out, r->subs[cur].name, r->subs[cur].n);
        w5buf_u8(out, '.');
        cur = r->subs[cur].parent_id;
    }
    if (h->domain_id >= r->ndom) return -1;
    const HstDom *d = &r->domains[h->domain_id];
    w5buf_put(out, d->name, d->n);
    w5buf_u8(out, '.');
    if (d->suffix_id >= r->nsuf) return -1;
    w5buf_put(out, r->suffixes[d->suffix_id].s, r->suffixes[d->suffix_id].n);
    return 0;
}

/* ---- URL5 */
typedef struct {
    uint8_t flags; /* 0x80=raw, 0x01=auth, 0x02=userinfo, 0x04=port, 0x08=path, 0x10=query, 0x20=frag */
    uint32_t scheme_id, host_id;
    char *userinfo, *port, *path, *query, *frag, *raw;
    uint32_t userinfo_n, port_n, path_n, query_n, frag_n, raw_n;
} Url5Ent;

static inline int sem_parse_url(const char *s, uint32_t n,
                                const char **scheme, uint32_t *scheme_n, int *has_auth,
                                const char **userinfo, uint32_t *userinfo_n,
                                const char **host, uint32_t *host_n, int *bracket_host,
                                const char **port, uint32_t *port_n,
                                const char **path, uint32_t *path_n,
                                const char **query, uint32_t *query_n,
                                const char **frag, uint32_t *frag_n) {
    *scheme = *userinfo = *host = *port = *path = *query = *frag = NULL;
    *scheme_n = *userinfo_n = *host_n = *port_n = *path_n = *query_n = *frag_n = 0;
    *has_auth = 0; *bracket_host = 0;
    uint32_t col = UINT32_MAX;
    for (uint32_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == ':') { col = i; break; }
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (i && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.')))) return 0;
    }
    if (col == 0 || col == UINT32_MAX) return 0;
    *scheme = s; *scheme_n = col;
    uint32_t p = col + 1;
    if (p + 2 <= n && s[p] == '/' && s[p + 1] == '/') {
        *has_auth = 1;
        p += 2;
        uint32_t auth_end = p;
        while (auth_end < n && s[auth_end] != '/' && s[auth_end] != '?' && s[auth_end] != '#') auth_end++;
        /* userinfo@host:port */
        uint32_t at = UINT32_MAX;
        for (uint32_t i = auth_end; i-- > p;) if (s[i] == '@') { at = i; break; }
        uint32_t hp = p;
        if (at != UINT32_MAX) { *userinfo = s + p; *userinfo_n = at - p; hp = at + 1; }
        if (hp < auth_end && s[hp] == '[') {
            uint32_t rb = hp + 1;
            while (rb < auth_end && s[rb] != ']') rb++;
            if (rb >= auth_end) return 0;
            *bracket_host = 1; *host = s + hp + 1; *host_n = rb - (hp + 1);
            if (rb + 1 < auth_end) {
                if (s[rb + 1] != ':') return 0;
                *port = s + rb + 2; *port_n = auth_end - (rb + 2);
            }
        } else {
            uint32_t pc = UINT32_MAX;
            for (uint32_t i = auth_end; i-- > hp;) if (s[i] == ':') { pc = i; break; }
            if (pc != UINT32_MAX) {
                *host = s + hp; *host_n = pc - hp;
                *port = s + pc + 1; *port_n = auth_end - (pc + 1);
            } else {
                *host = s + hp; *host_n = auth_end - hp;
            }
        }
        p = auth_end;
    } else return 0; /* require authority (scheme://...) for URL5 decomposition */
    uint32_t qpos = UINT32_MAX, fpos = UINT32_MAX;
    for (uint32_t i = p; i < n; i++) {
        if (s[i] == '?' && qpos == UINT32_MAX && fpos == UINT32_MAX) qpos = i;
        else if (s[i] == '#' && fpos == UINT32_MAX) { fpos = i; break; }
    }
    uint32_t path_end = qpos != UINT32_MAX ? qpos : (fpos != UINT32_MAX ? fpos : n);
    if (path_end > p) { *path = s + p; *path_n = path_end - p; }
    if (qpos != UINT32_MAX) {
        uint32_t q_end = fpos != UINT32_MAX ? fpos : n;
        *query = s + qpos + 1; *query_n = q_end - (qpos + 1);
    }
    if (fpos != UINT32_MAX) { *frag = s + fpos + 1; *frag_n = n - (fpos + 1); }
    return 1;
}

static inline int sem_url_build(const uint8_t *bytes, const uint64_t *ends, uint64_t n, const uint8_t *valid,
                                uint8_t **blob_out, uint64_t *blob_len, uint32_t *ids_out, uint32_t *n_unique_out, int *has_nat_out) {
    Hst5 reg = {0};
    SemStr *schemes = NULL; uint32_t nsch = 0, capsch = 0;
    Url5Ent *ents = NULL; uint32_t U = 0, capU = 0;
    int32_t *ht = NULL; uint32_t hm = 0;
    int has_nat = 0;

    for (uint64_t r = 0; r < n; r++) {
        if (valid && !valid[r]) { has_nat = 1; ids_out[r] = UINT32_MAX; continue; }
        uint64_t a = r ? ends[r - 1] : 0;
        uint32_t sl = (uint32_t)(ends[r] - a);
        const char *s = (const char *)(bytes + a);
        /* dedup raw string */
        if (!ht || (U + 1) * 2 > hm) {
            uint32_t nm = hm ? hm * 2 : 128;
            free(ht); ht = (int32_t *)w5_alloc(nm * 4);
            memset(ht, -1, nm * 4); hm = nm;
            for (uint32_t i = 0; i < U; i++) {
                uint32_t hp = sem_fnv(ents[i].raw, ents[i].raw_n, 42) & (nm - 1);
                while (ht[hp] >= 0) hp = (hp + 1) & (nm - 1);
                ht[hp] = (int32_t)i;
            }
        }
        uint32_t hp = sem_fnv(s, sl, 42) & (hm - 1);
        int32_t found = -1;
        while (ht[hp] >= 0) {
            uint32_t id = (uint32_t)ht[hp];
            if (ents[id].raw_n == sl && (!sl || !memcmp(ents[id].raw, s, sl))) { found = (int32_t)id; break; }
            hp = (hp + 1) & (hm - 1);
        }
        if (found >= 0) { ids_out[r] = (uint32_t)found; continue; }
        if (U == capU) { capU = capU ? capU * 2 : 64; ents = (Url5Ent *)w5_realloc(ents, capU * sizeof *ents); }
        uint32_t id = U++;
        Url5Ent *e = &ents[id];
        memset(e, 0, sizeof *e);
        e->raw = sem_dup(s, sl); e->raw_n = sl;
        const char *sc, *ui, *ho, *po, *pa, *qu, *fr;
        uint32_t scn, uin, hon, pon, pan, qun, frn;
        int ha = 0, bh = 0;
        if (sem_parse_url(s, sl, &sc, &scn, &ha, &ui, &uin, &ho, &hon, &bh, &po, &pon, &pa, &pan, &qu, &qun, &fr, &frn) && !bh) {
            /* find/add scheme */
            uint32_t sid = 0;
            for (; sid < nsch; sid++) if (schemes[sid].n == scn && !memcmp(schemes[sid].s, sc, scn)) break;
            if (sid == nsch) {
                if (nsch == capsch) { capsch = capsch ? capsch * 2 : 8; schemes = (SemStr *)w5_realloc(schemes, capsch * sizeof *schemes); }
                schemes[nsch].s = sem_dup(sc, scn); schemes[nsch].n = scn; nsch++;
            }
            uint32_t hid = hst5_add_host(&reg, ho, hon);
            /* verify exact round-trip */
            W5Buf chk = {0};
            w5buf_put(&chk, sc, scn);
            if (ha) w5buf_put(&chk, "://", 3);
            if (uin || (ha && memchr(s + (scn + 3), '@', (size_t)(ho - (s + scn + 3))))) { if (uin) w5buf_put(&chk, ui, uin); w5buf_u8(&chk, '@'); }
            if (reg.hosts[hid].type != HST_NONE || reg.hosts[hid].raw_n == 0) hst5_reconstruct(&reg, hid, &chk);
            if (pon) { w5buf_u8(&chk, ':'); w5buf_put(&chk, po, pon); }
            if (pan) w5buf_put(&chk, pa, pan);
            if (qu) { w5buf_u8(&chk, '?'); if (qun) w5buf_put(&chk, qu, qun); }
            if (fr) { w5buf_u8(&chk, '#'); if (frn) w5buf_put(&chk, fr, frn); }
            if (chk.n == sl && (!sl || !memcmp(chk.p, s, sl)) && reg.hosts[hid].type != HST_NONE) {
                e->flags = (uint8_t)(ha ? 0x01 : 0);
                if (uin) { e->flags |= 0x02; e->userinfo = sem_dup(ui, uin); e->userinfo_n = uin; }
                if (pon) { e->flags |= 0x04; e->port = sem_dup(po, pon); e->port_n = pon; }
                if (pan) { e->flags |= 0x08; e->path = sem_dup(pa, pan); e->path_n = pan; }
                if (qu)  { e->flags |= 0x10; e->query = sem_dup(qu, qun); e->query_n = qun; }
                if (fr)  { e->flags |= 0x20; e->frag = sem_dup(fr, frn); e->frag_n = frn; }
                e->scheme_id = sid; e->host_id = hid;
            } else {
                e->flags = 0x80;
            }
            free(chk.p);
        } else {
            e->flags = 0x80;
        }
        ht[hp] = (int32_t)id;
        ids_out[r] = id;
    }
    if (has_nat) for (uint64_t r = 0; r < n; r++) if (ids_out[r] == UINT32_MAX) ids_out[r] = U;

    W5Buf out = {0};
    w5buf_put(&out, "URL5", 4);
    w5buf_u8(&out, 1);
    w5buf_u8(&out, has_nat ? 1 : 0);
    w5buf_u16(&out, 0);
    hst5_write(&reg, &out);
    sem_put_uleb(&out, nsch);
    for (uint32_t i = 0; i < nsch; i++) sem_put_str(&out, schemes[i].s, schemes[i].n);
    sem_put_uleb(&out, U);
    for (uint32_t i = 0; i < U; i++) {
        const Url5Ent *e = &ents[i];
        w5buf_u8(&out, e->flags);
        if (e->flags & 0x80) sem_put_str(&out, e->raw, e->raw_n);
        else {
            sem_put_uleb(&out, e->scheme_id);
            sem_put_uleb(&out, e->host_id);
            if (e->flags & 0x02) sem_put_str(&out, e->userinfo, e->userinfo_n);
            if (e->flags & 0x04) sem_put_str(&out, e->port, e->port_n);
            if (e->flags & 0x08) sem_put_str(&out, e->path, e->path_n);
            if (e->flags & 0x10) sem_put_str(&out, e->query, e->query_n);
            if (e->flags & 0x20) sem_put_str(&out, e->frag, e->frag_n);
        }
    }
    hst5_free(&reg);
    for (uint32_t i = 0; i < nsch; i++) free(schemes[i].s);
    free(schemes);
    for (uint32_t i = 0; i < U; i++) {
        free(ents[i].userinfo); free(ents[i].port); free(ents[i].path);
        free(ents[i].query); free(ents[i].frag); free(ents[i].raw);
    }
    free(ents); free(ht);
    *blob_out = out.p; *blob_len = out.n; *n_unique_out = U; *has_nat_out = has_nat;
    return 0;
}

/* ---- EML5 */
typedef struct {
    uint8_t flags; /* 0x80=raw, 0x01=bracketed IP literal */
    uint32_t host_id;
    char *local, *raw;
    uint32_t local_n, raw_n;
} Eml5Ent;

static inline int sem_parse_email(const char *s, uint32_t n,
                                  const char **local, uint32_t *local_n,
                                  const char **host, uint32_t *host_n, int *bracketed) {
    *bracketed = 0;
    uint32_t at = UINT32_MAX;
    for (uint32_t i = n; i-- > 0;) if (s[i] == '@') { at = i; break; }
    if (at == 0 || at == UINT32_MAX || at + 1 >= n) return 0;
    *local = s; *local_n = at;
    const char *h = s + at + 1; uint32_t hn = n - (at + 1);
    if (hn >= 2 && h[0] == '[' && h[hn - 1] == ']') {
        *bracketed = 1; *host = h + 1; *host_n = hn - 2;
        return *host_n > 0;
    }
    *host = h; *host_n = hn;
    /* must contain a dot or be localhost */
    if (sem_str_eq_ci(h, hn, "localhost", 9)) return 1;
    for (uint32_t i = 0; i < hn; i++) if (h[i] == '.') return 1;
    return 0;
}

static inline int sem_eml_build(const uint8_t *bytes, const uint64_t *ends, uint64_t n, const uint8_t *valid,
                                uint8_t **blob_out, uint64_t *blob_len, uint32_t *ids_out, uint32_t *n_unique_out, int *has_nat_out) {
    Hst5 reg = {0};
    Eml5Ent *ents = NULL; uint32_t U = 0, capU = 0;
    int32_t *ht = NULL; uint32_t hm = 0;
    int has_nat = 0;

    for (uint64_t r = 0; r < n; r++) {
        if (valid && !valid[r]) { has_nat = 1; ids_out[r] = UINT32_MAX; continue; }
        uint64_t a = r ? ends[r - 1] : 0;
        uint32_t sl = (uint32_t)(ends[r] - a);
        const char *s = (const char *)(bytes + a);
        if (!ht || (U + 1) * 2 > hm) {
            uint32_t nm = hm ? hm * 2 : 128;
            free(ht); ht = (int32_t *)w5_alloc(nm * 4);
            memset(ht, -1, nm * 4); hm = nm;
            for (uint32_t i = 0; i < U; i++) {
                uint32_t hp = sem_fnv(ents[i].raw, ents[i].raw_n, 43) & (nm - 1);
                while (ht[hp] >= 0) hp = (hp + 1) & (nm - 1);
                ht[hp] = (int32_t)i;
            }
        }
        uint32_t hp = sem_fnv(s, sl, 43) & (hm - 1);
        int32_t found = -1;
        while (ht[hp] >= 0) {
            uint32_t id = (uint32_t)ht[hp];
            if (ents[id].raw_n == sl && (!sl || !memcmp(ents[id].raw, s, sl))) { found = (int32_t)id; break; }
            hp = (hp + 1) & (hm - 1);
        }
        if (found >= 0) { ids_out[r] = (uint32_t)found; continue; }
        if (U == capU) { capU = capU ? capU * 2 : 64; ents = (Eml5Ent *)w5_realloc(ents, capU * sizeof *ents); }
        uint32_t id = U++;
        Eml5Ent *e = &ents[id];
        memset(e, 0, sizeof *e);
        e->raw = sem_dup(s, sl); e->raw_n = sl;
        const char *lo, *ho; uint32_t lon, hon; int br = 0;
        if (sem_parse_email(s, sl, &lo, &lon, &ho, &hon, &br)) {
            uint32_t hid = hst5_add_host(&reg, ho, hon);
            if (reg.hosts[hid].type != HST_NONE) {
                e->flags = (uint8_t)(br ? 0x01 : 0);
                e->local = sem_dup(lo, lon); e->local_n = lon;
                e->host_id = hid;
            } else e->flags = 0x80;
        } else e->flags = 0x80;
        ht[hp] = (int32_t)id;
        ids_out[r] = id;
    }
    if (has_nat) for (uint64_t r = 0; r < n; r++) if (ids_out[r] == UINT32_MAX) ids_out[r] = U;

    W5Buf out = {0};
    w5buf_put(&out, "EML5", 4);
    w5buf_u8(&out, 1);
    w5buf_u8(&out, has_nat ? 1 : 0);
    w5buf_u16(&out, 0);
    hst5_write(&reg, &out);
    sem_put_uleb(&out, U);
    for (uint32_t i = 0; i < U; i++) {
        const Eml5Ent *e = &ents[i];
        w5buf_u8(&out, e->flags);
        if (e->flags & 0x80) sem_put_str(&out, e->raw, e->raw_n);
        else {
            sem_put_str(&out, e->local, e->local_n);
            sem_put_uleb(&out, e->host_id);
        }
    }
    hst5_free(&reg);
    for (uint32_t i = 0; i < U; i++) { free(ents[i].local); free(ents[i].raw); }
    free(ents); free(ht);
    *blob_out = out.p; *blob_len = out.n; *n_unique_out = U; *has_nat_out = has_nat;
    return 0;
}

/* ---- PHN5 */
typedef struct {
    const char *cc;
    const char *iso2; /* NULL if shared calling code */
    const char *name;
} CcInfo;
static const CcInfo SEM_CC_TBL[] = {
    {"1", NULL, NULL}, {"7", NULL, NULL},
    {"20", "EG", "Egypt"}, {"27", "ZA", "South Africa"}, {"30", "GR", "Greece"},
    {"31", "NL", "Netherlands"}, {"32", "BE", "Belgium"}, {"33", "FR", "France"},
    {"34", "ES", "Spain"}, {"36", "HU", "Hungary"}, {"39", "IT", "Italy"},
    {"40", "RO", "Romania"}, {"41", "CH", "Switzerland"}, {"43", "AT", "Austria"},
    {"44", NULL, NULL}, {"45", "DK", "Denmark"}, {"46", "SE", "Sweden"},
    {"47", "NO", "Norway"}, {"48", "PL", "Poland"}, {"49", "DE", "Germany"},
    {"51", "PE", "Peru"}, {"52", "MX", "Mexico"}, {"53", "CU", "Cuba"},
    {"54", "AR", "Argentina"}, {"55", "BR", "Brazil"}, {"56", "CL", "Chile"},
    {"57", "CO", "Colombia"}, {"58", "VE", "Venezuela"}, {"60", "MY", "Malaysia"},
    {"61", "AU", "Australia"}, {"62", "ID", "Indonesia"}, {"63", "PH", "Philippines"},
    {"64", "NZ", "New Zealand"}, {"65", "SG", "Singapore"}, {"66", "TH", "Thailand"},
    {"81", "JP", "Japan"}, {"82", "KR", "South Korea"}, {"84", "VN", "Vietnam"},
    {"86", "CN", "China"}, {"90", "TR", "Turkey"}, {"91", "IN", "India"},
    {"92", "PK", "Pakistan"}, {"93", "AF", "Afghanistan"}, {"94", "LK", "Sri Lanka"},
    {"95", "MM", "Myanmar"}, {"98", "IR", "Iran"}
};
static inline const CcInfo *sem_lookup_cc(const char *digits, uint32_t dn, uint32_t *cc_len) {
    if (dn < 2) return NULL;
    if (digits[0] == '1' || digits[0] == '7') {
        *cc_len = 1;
        return &SEM_CC_TBL[digits[0] == '1' ? 0 : 1];
    }
    for (size_t i = 2; i < sizeof(SEM_CC_TBL) / sizeof(SEM_CC_TBL[0]); i++) {
        if (digits[0] == SEM_CC_TBL[i].cc[0] && digits[1] == SEM_CC_TBL[i].cc[1]) {
            *cc_len = 2;
            return &SEM_CC_TBL[i];
        }
    }
    if (dn >= 3) { *cc_len = 3; return NULL; }
    return NULL;
}
typedef struct { uint32_t cc_id; char iso2[2]; char *name; uint32_t name_n; } PhnCountry;
typedef struct {
    uint8_t flags; /* 0x80=raw, bits 0..1: 0=+cc<nat>, 1=+cc <nat>, 2=raw_fmt, 0x04=has_ext, 0x08=has_country */
    uint8_t num_type;
    uint32_t cc_id, country_id;
    char *nat, *ext, *raw;
    uint32_t nat_n, ext_n, raw_n;
} Phn5Ent;

static inline int sem_parse_phone(const char *s, uint32_t n,
                                  char cc[4], uint32_t *cc_n,
                                  char nat[20], uint32_t *nat_n,
                                  char ext[16], uint32_t *ext_n,
                                  const char **iso2, const char **cname, int *fmt) {
    *cc_n = *nat_n = *ext_n = 0; *iso2 = *cname = NULL; *fmt = 2;
    if (n < 7 || s[0] != '+') return 0;
    /* optional extension: " ext. 402", " ext 402", " x402" */
    uint32_t main_end = n;
    for (uint32_t i = 1; i + 1 < n; i++) {
        if ((s[i] == 'x' || s[i] == 'X') && s[i + 1] >= '0' && s[i + 1] <= '9') {
            uint32_t ep = i + 1, en = 0;
            while (ep < n && s[ep] >= '0' && s[ep] <= '9' && en < 15) ext[en++] = s[ep++];
            if (ep == n && en > 0) { *ext_n = en; ext[en] = 0; main_end = i; while (main_end > 1 && s[main_end - 1] == ' ') main_end--; break; }
        }
        if (i + 4 < n && sem_str_eq_ci(s + i, 3, "ext", 3)) {
            uint32_t ep = i + 3;
            if (ep < n && s[ep] == '.') ep++;
            while (ep < n && s[ep] == ' ') ep++;
            uint32_t en = 0;
            while (ep < n && s[ep] >= '0' && s[ep] <= '9' && en < 15) ext[en++] = s[ep++];
            if (ep == n && en > 0) { *ext_n = en; ext[en] = 0; main_end = i; while (main_end > 1 && s[main_end - 1] == ' ') main_end--; break; }
        }
    }
    char digits[20]; uint32_t dn = 0;
    for (uint32_t i = 1; i < main_end; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') { if (dn >= 15) return 0; digits[dn++] = c; }
        else if (c != ' ' && c != '-' && c != '(' && c != ')' && c != '.') return 0;
    }
    if (dn < 6 || dn > 15) return 0;
    uint32_t ccl = 0;
    const CcInfo *info = sem_lookup_cc(digits, dn, &ccl);
    if (!ccl || ccl >= dn) return 0;
    memcpy(cc, digits, ccl); cc[ccl] = 0; *cc_n = ccl;
    memcpy(nat, digits + ccl, dn - ccl); nat[dn - ccl] = 0; *nat_n = dn - ccl;
    if (info && info->iso2) { *iso2 = info->iso2; *cname = info->name; }
    if (*ext_n == 0) {
        if (main_end == 1 + dn) *fmt = 0;
        else if (main_end == 2 + dn && s[1 + ccl] == ' ') *fmt = 1;
    }
    return 1;
}

static inline int sem_phn_build(const uint8_t *bytes, const uint64_t *ends, uint64_t n, const uint8_t *valid,
                                uint8_t **blob_out, uint64_t *blob_len, uint32_t *ids_out, uint32_t *n_unique_out, int *has_nat_out) {
    SemStr *ccs = NULL; uint32_t ncc = 0, capcc = 0;
    PhnCountry *ctry = NULL; uint32_t nct = 0, capct = 0;
    Phn5Ent *ents = NULL; uint32_t U = 0, capU = 0;
    int32_t *ht = NULL; uint32_t hm = 0;
    int has_nat = 0;

    for (uint64_t r = 0; r < n; r++) {
        if (valid && !valid[r]) { has_nat = 1; ids_out[r] = UINT32_MAX; continue; }
        uint64_t a = r ? ends[r - 1] : 0;
        uint32_t sl = (uint32_t)(ends[r] - a);
        const char *s = (const char *)(bytes + a);
        if (!ht || (U + 1) * 2 > hm) {
            uint32_t nm = hm ? hm * 2 : 128;
            free(ht); ht = (int32_t *)w5_alloc(nm * 4);
            memset(ht, -1, nm * 4); hm = nm;
            for (uint32_t i = 0; i < U; i++) {
                uint32_t hp = sem_fnv(ents[i].raw, ents[i].raw_n, 44) & (nm - 1);
                while (ht[hp] >= 0) hp = (hp + 1) & (nm - 1);
                ht[hp] = (int32_t)i;
            }
        }
        uint32_t hp = sem_fnv(s, sl, 44) & (hm - 1);
        int32_t found = -1;
        while (ht[hp] >= 0) {
            uint32_t id = (uint32_t)ht[hp];
            if (ents[id].raw_n == sl && (!sl || !memcmp(ents[id].raw, s, sl))) { found = (int32_t)id; break; }
            hp = (hp + 1) & (hm - 1);
        }
        if (found >= 0) { ids_out[r] = (uint32_t)found; continue; }
        if (U == capU) { capU = capU ? capU * 2 : 64; ents = (Phn5Ent *)w5_realloc(ents, capU * sizeof *ents); }
        uint32_t id = U++;
        Phn5Ent *e = &ents[id];
        memset(e, 0, sizeof *e);
        e->raw = sem_dup(s, sl); e->raw_n = sl;
        char cc[4], nat[20], ext[16]; uint32_t ccn = 0, natn = 0, extn = 0;
        const char *iso2 = NULL, *cname = NULL; int fmt = 2;
        if (sem_parse_phone(s, sl, cc, &ccn, nat, &natn, ext, &extn, &iso2, &cname, &fmt)) {
            uint32_t cid = 0;
            for (; cid < ncc; cid++) if (ccs[cid].n == ccn && !memcmp(ccs[cid].s, cc, ccn)) break;
            if (cid == ncc) {
                if (ncc == capcc) { capcc = capcc ? capcc * 2 : 8; ccs = (SemStr *)w5_realloc(ccs, capcc * sizeof *ccs); }
                ccs[ncc].s = sem_dup(cc, ccn); ccs[ncc].n = ccn; ncc++;
            }
            uint32_t ctid = UINT32_MAX;
            if (iso2) {
                for (uint32_t j = 0; j < nct; j++) if (ctry[j].iso2[0] == iso2[0] && ctry[j].iso2[1] == iso2[1]) { ctid = j; break; }
                if (ctid == UINT32_MAX) {
                    if (nct == capct) { capct = capct ? capct * 2 : 8; ctry = (PhnCountry *)w5_realloc(ctry, capct * sizeof *ctry); }
                    ctid = nct++;
                    ctry[ctid].cc_id = cid;
                    ctry[ctid].iso2[0] = iso2[0]; ctry[ctid].iso2[1] = iso2[1];
                    ctry[ctid].name_n = (uint32_t)strlen(cname);
                    ctry[ctid].name = sem_dup(cname, ctry[ctid].name_n);
                }
            }
            e->flags = (uint8_t)(fmt & 3);
            if (extn) { e->flags |= 0x04; e->ext = sem_dup(ext, extn); e->ext_n = extn; }
            if (ctid != UINT32_MAX) { e->flags |= 0x08; e->country_id = ctid; }
            e->cc_id = cid;
            e->nat = sem_dup(nat, natn); e->nat_n = natn;
        } else {
            e->flags = 0x80;
        }
        ht[hp] = (int32_t)id;
        ids_out[r] = id;
    }
    if (has_nat) for (uint64_t r = 0; r < n; r++) if (ids_out[r] == UINT32_MAX) ids_out[r] = U;

    W5Buf out = {0};
    w5buf_put(&out, "PHN5", 4);
    w5buf_u8(&out, 1);
    w5buf_u8(&out, has_nat ? 1 : 0);
    w5buf_u16(&out, 0);
    sem_put_uleb(&out, ncc);
    for (uint32_t i = 0; i < ncc; i++) sem_put_str(&out, ccs[i].s, ccs[i].n);
    sem_put_uleb(&out, nct);
    for (uint32_t i = 0; i < nct; i++) {
        sem_put_uleb(&out, ctry[i].cc_id);
        w5buf_put(&out, ctry[i].iso2, 2);
        sem_put_str(&out, ctry[i].name, ctry[i].name_n);
    }
    sem_put_uleb(&out, U);
    for (uint32_t i = 0; i < U; i++) {
        const Phn5Ent *e = &ents[i];
        w5buf_u8(&out, e->flags);
        if (e->flags & 0x80) sem_put_str(&out, e->raw, e->raw_n);
        else {
            sem_put_uleb(&out, e->cc_id);
            if (e->flags & 0x08) sem_put_uleb(&out, e->country_id);
            w5buf_u8(&out, e->num_type);
            sem_put_str(&out, e->nat, e->nat_n);
            if (e->flags & 0x04) sem_put_str(&out, e->ext, e->ext_n);
            if ((e->flags & 3) == 2) sem_put_str(&out, e->raw, e->raw_n);
        }
    }
    for (uint32_t i = 0; i < ncc; i++) free(ccs[i].s);
    free(ccs);
    for (uint32_t i = 0; i < nct; i++) free(ctry[i].name);
    free(ctry);
    for (uint32_t i = 0; i < U; i++) { free(ents[i].nat); free(ents[i].ext); free(ents[i].raw); }
    free(ents); free(ht);
    *blob_out = out.p; *blob_len = out.n; *n_unique_out = U; *has_nat_out = has_nat;
    return 0;
}

/* about how many bytes these take once compressed */
static uint64_t about_size(const void *p, uint64_t n) {
    if (!n) return 0;
    size_t cap = ZSTD_compressBound(n);
    void *b = w5_alloc(cap);
    size_t z = ZSTD_compress(b, cap, p, n, 3);
    free(b);
    return ZSTD_isError(z) ? n : z;
}
/* numbers the way a delta filter and a byte split leave them */
static uint64_t about_size_delta(const void *p, uint64_t n) {
    uint8_t *t = (uint8_t *)w5_alloc(n * 8 + 1);
    const uint8_t *s = (const uint8_t *)p;
    uint64_t was = 0;
    for (uint64_t r = 0; r < n; r++) { uint64_t v, d; memcpy(&v, s + 8 * r, 8); d = v - was; was = v; d = d << 1 ^ (uint64_t)-(int64_t)(d >> 63); for (int k = 0; k < 8; k++) t[(uint64_t)k * n + r] = (uint8_t)(d >> (8 * k)); }
    uint64_t z = about_size(t, n * 8);
    free(t);
    return z;
}
/* the plain ways to store these texts: as they are, or each different one once and its number per row */
static uint64_t about_size_text(const uint8_t *bytes, const uint64_t *ends, uint64_t n, const uint8_t *valid) {
    uint64_t *len = (uint64_t *)w5_alloc(n * 8 + 8), a = 0, un = 0, nu = 0;
    uint32_t *id = (uint32_t *)w5_alloc(n * 4 + 4);
    memset(len, 0, (size_t)n * 8 + 8); memset(id, 0, (size_t)n * 4 + 4);                                 /* null rows get no number below */
    uint8_t *u = (uint8_t *)w5_alloc(ends[n - 1] + 1); u[0] = 0;
    uint64_t cap = 16;
    while (cap < 2 * n) cap *= 2;
    uint32_t *slot = (uint32_t *)calloc(cap, 4);                     /* 1 + the row where a text came first */
    if (!slot) abort();
    for (uint64_t r = 0; r < n; r++) {
        uint64_t l = ends[r] - a, h = 1469598103934665603ull;
        len[r] = l; id[r] = 0;
        if (!valid || valid[r]) {
            for (uint64_t k = 0; k < l; k++) h = (h ^ bytes[a + k]) * 1099511628211ull;
            for (h = (h ^ h >> 29) & (cap - 1);; h = (h + 1) & (cap - 1)) {
                if (!slot[h]) { slot[h] = (uint32_t)r + 1; id[r] = (uint32_t)nu++; memcpy(u + un, bytes + a, l); un += l; break; }
                uint64_t q = slot[h] - 1, qa = q ? ends[q - 1] : 0;
                if (len[q] == l && !memcmp(bytes + qa, bytes + a, l)) { id[r] = id[q]; break; }
            }
        }
        a = ends[r];
    }
    uint64_t plain = about_size(bytes, ends[n - 1]) + about_size_delta(len, n), once = nu * 2 < n ? about_size(u, un) + about_size(id, n * 4) + nu : UINT64_MAX;
    free(slot); free(len); free(id); free(u);
    return plain < once ? plain : once;
}

/* Auto-detect semantic string kind for W5I_TEXT columns */
static inline int sem_detect_kind(const uint8_t *bytes, const uint64_t *ends, uint64_t n, const uint8_t *valid) {
    if (n < 4) return 0;
    uint64_t step = n > 64 ? n / 64 : 1;
    uint64_t tested = 0, urls = 0, emls = 0, phns = 0;
    for (uint64_t r = 0; r < n && tested < 64; r += step) {
        if (valid && !valid[r]) continue;
        uint64_t a = r ? ends[r - 1] : 0;
        uint32_t sl = (uint32_t)(ends[r] - a);
        const char *s = (const char *)(bytes + a);
        tested++;
        const char *sc, *ui, *ho, *po, *pa, *qu, *fr;
        uint32_t scn, uin, hon, pon, pan, qun, frn; int ha, bh;
        if (sem_parse_url(s, sl, &sc, &scn, &ha, &ui, &uin, &ho, &hon, &bh, &po, &pon, &pa, &pan, &qu, &qun, &fr, &frn)) urls++;
        else if (sem_parse_email(s, sl, &ui, &uin, &ho, &hon, &bh)) emls++;
        else {
            char cc[4], nat[20], ext[16]; uint32_t ccn, natn, extn; const char *i2, *cn; int fmt;
            if (sem_parse_phone(s, sl, cc, &ccn, nat, &natn, ext, &extn, &i2, &cn, &fmt)) phns++;
        }
    }
    if (tested < 4) return 0;
    if (urls * 5 >= tested * 4) return W5I_URL;
    if (emls * 5 >= tested * 4) return W5I_EMAIL;
    if (phns * 5 >= tested * 4) return W5I_PHONE;
    return 0;
}

/* Reader struct for URL5/EML5/PHN5 decoded blob */
typedef struct {
    int kind; /* W5I_URL, W5I_EMAIL, W5I_PHONE */
    int has_nat;
    Hst5 reg;
    SemStr *schemes; uint32_t nsch;
    SemStr *ccs;     uint32_t ncc;
    PhnCountry *ctry; uint32_t nct;
    uint32_t U;
    /* Per unique entry: reconstructed string stored directly for O(1) fetch & find,
     * plus compact foreign keys for w5r_url_find_domain / w5r_phone_find_cc. */
    SemStr *strs;
    uint32_t *host_ids; /* URL5/EML5: host_id or UINT32_MAX */
    uint32_t *cc_ids;   /* PHN5: cc_id or UINT32_MAX */
} SemTable;

static inline void sem_table_free(SemTable *t) {
    if (!t) return;
    hst5_free(&t->reg);
    for (uint32_t i = 0; i < t->nsch; i++) free(t->schemes[i].s);
    free(t->schemes);
    for (uint32_t i = 0; i < t->ncc; i++) free(t->ccs[i].s);
    free(t->ccs);
    for (uint32_t i = 0; i < t->nct; i++) free(t->ctry[i].name);
    free(t->ctry);
    for (uint32_t i = 0; i < t->U; i++) free(t->strs[i].s);
    free(t->strs);
    free(t->host_ids);
    free(t->cc_ids);
    memset(t, 0, sizeof *t);
}

static inline int sem_is_magic(const uint8_t *buf, uint64_t len) {
    if (!buf || len < 8) return 0;
    if (!memcmp(buf, "URL5", 4)) return W5I_URL;
    if (!memcmp(buf, "EML5", 4)) return W5I_EMAIL;
    if (!memcmp(buf, "PHN5", 4)) return W5I_PHONE;
    return 0;
}

static inline int sem_table_open(const uint8_t *buf, uint64_t len, SemTable *t) {
    memset(t, 0, sizeof *t);
    int kind = sem_is_magic(buf, len);
    if (!kind || buf[4] != 1) return -1;
    t->kind = kind;
    t->has_nat = buf[5] & 1;
    uint64_t at = 8;
    if (kind == W5I_URL || kind == W5I_EMAIL) {
        if (hst5_read(buf, len, &at, &t->reg)) { sem_table_free(t); return -1; }
        if (kind == W5I_URL) {
            if (sem_get_uleb(buf, len, &at, &t->nsch)) { sem_table_free(t); return -1; }
            if (t->nsch) {
                if (t->nsch > len - at) { t->nsch = 0; sem_table_free(t); return -1; }
                t->schemes = (SemStr *)w5_zalloc(t->nsch * sizeof *t->schemes);
                for (uint32_t i = 0; i < t->nsch; i++) {
                    const char *s; uint32_t sn;
                    if (sem_get_str(buf, len, &at, &s, &sn)) { sem_table_free(t); return -1; }
                    t->schemes[i].s = sem_dup(s, sn); t->schemes[i].n = sn;
                }
            }
        }
        if (sem_get_uleb(buf, len, &at, &t->U)) { sem_table_free(t); return -1; }
        if (t->U) {
            if (t->U > len - at) { t->U = 0; sem_table_free(t); return -1; }
            t->strs = (SemStr *)w5_zalloc(t->U * sizeof *t->strs);
            t->host_ids = (uint32_t *)w5_alloc((size_t)t->U * 4);
            for (uint32_t i = 0; i < t->U; i++) {
                if (at >= len) { sem_table_free(t); return -1; }
                uint8_t fl = buf[at++];
                W5Buf out = {0};
                if (fl & 0x80) {
                    const char *s; uint32_t sn;
                    if (sem_get_str(buf, len, &at, &s, &sn)) { sem_table_free(t); return -1; }
                    w5buf_put(&out, s, sn);
                    t->host_ids[i] = UINT32_MAX;
                } else if (kind == W5I_URL) {
                    uint32_t sid, hid;
                    if (sem_get_uleb(buf, len, &at, &sid) || sid >= t->nsch || sem_get_uleb(buf, len, &at, &hid) || hid >= t->reg.nhost) { sem_table_free(t); return -1; }
                    t->host_ids[i] = hid;
                    w5buf_put(&out, t->schemes[sid].s, t->schemes[sid].n);
                    if (fl & 0x01) w5buf_put(&out, "://", 3);
                    const char *s; uint32_t sn;
                    if (fl & 0x02) { if (sem_get_str(buf, len, &at, &s, &sn)) { free(out.p); sem_table_free(t); return -1; } w5buf_put(&out, s, sn); w5buf_u8(&out, '@'); }
                    if (hst5_reconstruct(&t->reg, hid, &out)) { free(out.p); sem_table_free(t); return -1; }
                    if (fl & 0x04) { if (sem_get_str(buf, len, &at, &s, &sn)) { free(out.p); sem_table_free(t); return -1; } w5buf_u8(&out, ':'); w5buf_put(&out, s, sn); }
                    if (fl & 0x08) { if (sem_get_str(buf, len, &at, &s, &sn)) { free(out.p); sem_table_free(t); return -1; } w5buf_put(&out, s, sn); }
                    if (fl & 0x10) { if (sem_get_str(buf, len, &at, &s, &sn)) { free(out.p); sem_table_free(t); return -1; } w5buf_u8(&out, '?'); w5buf_put(&out, s, sn); }
                    if (fl & 0x20) { if (sem_get_str(buf, len, &at, &s, &sn)) { free(out.p); sem_table_free(t); return -1; } w5buf_u8(&out, '#'); w5buf_put(&out, s, sn); }
                } else {
                    const char *lo; uint32_t lon, hid;
                    if (sem_get_str(buf, len, &at, &lo, &lon) || sem_get_uleb(buf, len, &at, &hid) || hid >= t->reg.nhost) { sem_table_free(t); return -1; }
                    t->host_ids[i] = hid;
                    w5buf_put(&out, lo, lon);
                    w5buf_u8(&out, '@');
                    if (fl & 0x01) w5buf_u8(&out, '[');
                    if (hst5_reconstruct(&t->reg, hid, &out)) { free(out.p); sem_table_free(t); return -1; }
                    if (fl & 0x01) w5buf_u8(&out, ']');
                }
                t->strs[i].s = out.p ? (char *)out.p : sem_dup("", 0);
                t->strs[i].n = (uint32_t)out.n;
            }
        }
    } else if (kind == W5I_PHONE) {
        if (sem_get_uleb(buf, len, &at, &t->ncc)) { sem_table_free(t); return -1; }
        if (t->ncc) {
            if (t->ncc > len - at) { t->ncc = 0; sem_table_free(t); return -1; }
            t->ccs = (SemStr *)w5_zalloc(t->ncc * sizeof *t->ccs);
            for (uint32_t i = 0; i < t->ncc; i++) {
                const char *s; uint32_t sn;
                if (sem_get_str(buf, len, &at, &s, &sn)) { sem_table_free(t); return -1; }
                t->ccs[i].s = sem_dup(s, sn); t->ccs[i].n = sn;
            }
        }
        if (sem_get_uleb(buf, len, &at, &t->nct)) { sem_table_free(t); return -1; }
        if (t->nct) {
            if (t->nct > len - at) { t->nct = 0; sem_table_free(t); return -1; }
            t->ctry = (PhnCountry *)w5_zalloc(t->nct * sizeof *t->ctry);
            for (uint32_t i = 0; i < t->nct; i++) {
                uint32_t cid, sn; const char *s;
                if (sem_get_uleb(buf, len, &at, &cid) || cid >= t->ncc || at + 2 > len) { sem_table_free(t); return -1; }
                t->ctry[i].cc_id = cid;
                t->ctry[i].iso2[0] = (char)buf[at++]; t->ctry[i].iso2[1] = (char)buf[at++];
                if (sem_get_str(buf, len, &at, &s, &sn)) { sem_table_free(t); return -1; }
                t->ctry[i].name = sem_dup(s, sn); t->ctry[i].name_n = sn;
            }
        }
        if (sem_get_uleb(buf, len, &at, &t->U)) { sem_table_free(t); return -1; }
        if (t->U) {
            if (t->U > len - at) { t->U = 0; sem_table_free(t); return -1; }
            t->strs = (SemStr *)w5_zalloc(t->U * sizeof *t->strs);
            t->cc_ids = (uint32_t *)w5_alloc((size_t)t->U * 4);
            for (uint32_t i = 0; i < t->U; i++) {
                if (at >= len) { sem_table_free(t); return -1; }
                uint8_t fl = buf[at++];
                W5Buf out = {0};
                if (fl & 0x80) {
                    const char *s; uint32_t sn;
                    if (sem_get_str(buf, len, &at, &s, &sn)) { sem_table_free(t); return -1; }
                    w5buf_put(&out, s, sn);
                    t->cc_ids[i] = UINT32_MAX;
                } else {
                    uint32_t cid, ctid = UINT32_MAX;
                    if (sem_get_uleb(buf, len, &at, &cid) || cid >= t->ncc) { sem_table_free(t); return -1; }
                    if (fl & 0x08) { if (sem_get_uleb(buf, len, &at, &ctid) || ctid >= t->nct) { sem_table_free(t); return -1; } }
                    if (at >= len) { sem_table_free(t); return -1; }
                    at++; /* num_type */
                    const char *nat, *ext = NULL, *raw = NULL; uint32_t natn, extn = 0, rawn = 0;
                    if (sem_get_str(buf, len, &at, &nat, &natn)) { sem_table_free(t); return -1; }
                    if (fl & 0x04) { if (sem_get_str(buf, len, &at, &ext, &extn)) { sem_table_free(t); return -1; } }
                    if ((fl & 3) == 2) { if (sem_get_str(buf, len, &at, &raw, &rawn)) { sem_table_free(t); return -1; } }
                    t->cc_ids[i] = cid;
                    if ((fl & 3) == 2) w5buf_put(&out, raw, rawn);
                    else {
                        w5buf_u8(&out, '+');
                        w5buf_put(&out, t->ccs[cid].s, t->ccs[cid].n);
                        if ((fl & 3) == 1) w5buf_u8(&out, ' ');
                        w5buf_put(&out, nat, natn);
                    }
                }
                t->strs[i].s = out.p ? (char *)out.p : sem_dup("", 0);
                t->strs[i].n = (uint32_t)out.n;
            }
        }
    }
    if (at != len) { sem_table_free(t); return -1; }
    return 0;
}
