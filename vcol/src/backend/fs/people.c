/* people.c: users, groups, roles and policies, and the one place where it is decided what somebody may do (fsr_right). Part of vcol.c.
 *   right = (what the class has | all GRANTs) & all LIMITs & ~all DENYs
 * The rules are those of all folders above and of the entry, for the user, all groups and roles they are in, and everybody; only rules that are valid now. The order never matters.
 * Rust works out the same by itself from the same rows (check.h). When the two differ nobody gets anything: then one of them has a fault.
 * What is missing or damaged never means "no rule": the call fails. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_people_part_of_vcol_c;
#else

#define FSR_MOST 1000000u                                             /* rows of one of these tables */

typedef struct { uint64_t id, tenant, signin, row; int kind, suspended; } FsPrincipal;
typedef struct { uint64_t member, of, row; int64_t from, to; } FsMember;
typedef struct { uint64_t id, home; int suspended; } FsHouse;         /* a tenant, as far as rights are concerned. What it uses: FsTenant */
typedef struct { uint64_t id, tenant, uses, row; int enabled; } FsPolicy;
typedef struct { uint64_t policy, id, principal, by, row; int64_t from, to; uint32_t effect, mask, reach; } FsRule;
struct FsPeople {
    FsPrincipal *principal; FsMember *member; FsPolicy *policy; FsRule *rule;      /* by id; members by member and group; rules by policy and id */
    FsHouse *tenant; uint64_t *home;                                  /* by id; home: pairs of the id of the folder and that of the tenant, by the folder */
    uint32_t nprincipal, nmember, npolicy, nrule, ntenant;
    VcolSafeFsRights *safe;
    uint64_t who, *in; uint32_t nin; int64_t since, until;            /* who, and all they are in (by id), right while since <= now < until. nin 0: nobody yet */
};

static void fsr_free(FsPeople *f) { if (!f) return; if (f->safe) vcol_safe_fs_rights_close(f->safe); free(f->principal); free(f->member); free(f->policy); free(f->rule); free(f->tenant); free(f->home); free(f->in); free(f); }
static void fsr_forget(Vfs *v) { fsr_free(v->people); v->people = NULL; }
static int fsr_by_id(const void *a, const void *b) { return fsn_cmp_id(a, b); }      /* FsPrincipal, FsPolicy */
static int fsr_by_two(const void *a, const void *b) { const int c = fsn_cmp_id(a, b); return c ? c : fsn_cmp_id((const uint8_t *)a + 8, (const uint8_t *)b + 8); }      /* FsMember, FsRule */
static const void *fsr_find(const void *rows, uint32_t n, size_t width, uint64_t id) {      /* the first one that begins with this id */
    uint32_t lo = 0, hi = n;
    while (lo < hi) { const uint32_t m = lo + (hi - lo) / 2; uint64_t x; memcpy(&x, (const uint8_t *)rows + m * width, 8); if (x < id) lo = m + 1; else hi = m; }
    if (lo == n) return NULL;
    uint64_t x;
    memcpy(&x, (const uint8_t *)rows + lo * width, 8);
    return x == id ? (const uint8_t *)rows + lo * width : NULL;
}
static const FsPrincipal *fsr_principal(const FsPeople *f, uint64_t id) { return (const FsPrincipal *)fsr_find(f->principal, f->nprincipal, sizeof *f->principal, id); }
static const FsPolicy *fsr_policy(const FsPeople *f, uint64_t id) { return (const FsPolicy *)fsr_find(f->policy, f->npolicy, sizeof *f->policy, id); }

static const FsHouse *fsr_tenant(const FsPeople *f, uint64_t id) { return (const FsHouse *)fsr_find(f->tenant, f->ntenant, sizeof *f->tenant, id); }
static uint64_t fsr_home(const FsPeople *f, uint64_t folder) {        /* whose top folder this is, 0: nobody's */
    const void *p = fsr_find(f->home, f->ntenant, 16, folder);
    uint64_t id = 0;
    if (p) memcpy(&id, (const uint8_t *)p + 8, 8);
    return id;
}

/* ================================================================ from the tables */

static int fsr_check(const FsPeople *f, uint64_t next, char *err, size_t errlen) {      /* circles are looked for in Rust; here fsr_who stops after VFS_GROUPS_DEEP steps */
#define NO(what, id) return FST_BAD("file system: " what, VU_U(id))
    const FsPrincipal *admin = fsr_principal(f, VFS_ADMIN), *all = fsr_principal(f, VFS_EVERYBODY);
    if (!admin || admin->kind != VFS_USER || admin->suspended || !all) return FST_BAD("file system: the administrator or everybody is missing");
    for (uint32_t k = 0; k < f->ntenant; k++) {
        const FsHouse *x = &f->tenant[k];
        uint64_t a = 0, b = 0;
        if (k) { memcpy(&a, (const uint8_t *)f->home + 16 * (size_t)(k - 1), 8); memcpy(&b, (const uint8_t *)f->home + 16 * (size_t)k, 8); }
        if ((k && x[-1].id == x->id) || x->id < FST_FIRST || x->id >= next || x->home < FST_FIRST || x->home >= next || (k && a == b)) NO("tenant %llu cannot be", x->id);
    }
    for (uint32_t k = 0; k < f->nprincipal; k++) {
        const FsPrincipal *x = &f->principal[k];
        if (x->tenant && (x->id < FST_FIRST || !fsr_tenant(f, x->tenant))) NO("principal %llu belongs to a tenant that is not there", x->id);
        if ((k && x[-1].id == x->id) || !x->id || x->id >= next || (x->id < FST_FIRST && x->id != VFS_ADMIN && x->id != VFS_EVERYBODY)) NO("principal %llu cannot be", x->id);
        if (x->kind < VFS_USER || x->kind > VFS_ALLUSERS || (x->kind == VFS_ALLUSERS) != (x->id == VFS_EVERYBODY) || (x->suspended && x->kind != VFS_USER)) NO("principal %llu is damaged", x->id);
    }
    for (uint32_t k = 0; k < f->nmember; k++) {
        const FsMember *x = &f->member[k];
        const FsPrincipal *a = fsr_principal(f, x->member), *b = fsr_principal(f, x->of);
        if (!a || !b || a->kind == VFS_ALLUSERS || (b->kind != VFS_USERS && b->kind != VFS_ROLE) || a->id == b->id || a->tenant != b->tenant || x->from >= x->to) NO("a membership of %llu is damaged", x->member);
        if (k && !fsr_by_two(&x[-1], x)) NO("a membership of %llu is there twice", x->member);
    }
    for (uint32_t k = 0; k < f->npolicy; k++) if ((k && f->policy[k - 1].id == f->policy[k].id) || f->policy[k].id < FST_FIRST || f->policy[k].id >= next) NO("policy %llu cannot be", f->policy[k].id);
    for (uint32_t k = 0; k < f->nrule; k++) {
        const FsRule *x = &f->rule[k];
        const FsPolicy *p = fsr_policy(f, x->policy);
        const FsPrincipal *a = fsr_principal(f, x->principal), *by = fsr_principal(f, x->by);
        if (!p || !a || !by || (a->id != VFS_EVERYBODY && a->tenant != p->tenant) || (k && !fsr_by_two(&x[-1], x)) || x->id < FST_FIRST || x->id >= next) NO("rule %llu belongs to nothing", x->id);
        if (x->effect < VFS_GRANT || x->effect > VFS_DENY || !x->mask || x->mask > VFS_ALL || x->reach < VFS_THIS || x->reach > VFS_BOTH || x->from >= x->to) NO("rule %llu is damaged", x->id);
    }
    return VU_OK;
#undef NO
}
static int fsr_copy(FsPeople *f, char *err, size_t errlen) {          /* check.h */
    WJBuf o = {0};
    char why[300] = "";
    wjb_put(&o, "VFSR", 4); fst_put32(&o, 1); fst_put32(&o, f->nprincipal); fst_put32(&o, f->nmember); fst_put32(&o, f->npolicy); fst_put32(&o, f->nrule); fst_put32(&o, f->ntenant);
    for (uint32_t k = 0; k < f->ntenant; k++) { const FsHouse *x = &f->tenant[k]; fst_put64(&o, x->id); fst_put64(&o, x->home); fst_put32(&o, (uint32_t)x->suspended); fst_put32(&o, 0); }
    for (uint32_t k = 0; k < f->nprincipal; k++) { const FsPrincipal *x = &f->principal[k]; fst_put64(&o, x->id); fst_put64(&o, x->tenant); fst_put32(&o, (uint32_t)x->kind); fst_put32(&o, (uint32_t)x->suspended); }
    for (uint32_t k = 0; k < f->nmember; k++) { const FsMember *x = &f->member[k]; fst_put64(&o, x->member); fst_put64(&o, x->of); fst_put64(&o, (uint64_t)x->from); fst_put64(&o, (uint64_t)x->to); }
    for (uint32_t k = 0; k < f->npolicy; k++) { const FsPolicy *x = &f->policy[k]; fst_put64(&o, x->id); fst_put64(&o, x->tenant); fst_put32(&o, (uint32_t)x->enabled); fst_put32(&o, 0); }
    for (uint32_t k = 0; k < f->nrule; k++) {
        const FsRule *x = &f->rule[k];
        fst_put64(&o, x->id); fst_put64(&o, x->policy); fst_put64(&o, x->principal); fst_put64(&o, x->by); fst_put64(&o, (uint64_t)x->from); fst_put64(&o, (uint64_t)x->to);
        fst_put32(&o, x->effect); fst_put32(&o, x->mask); fst_put32(&o, x->reach); fst_put32(&o, 0);
    }
    f->safe = vcol_safe_fs_rights_open(o.p, o.n, why, sizeof why);
    free(o.p);
    return f->safe ? VU_OK : FST_BAD("file system: users and rules: %s", why);
}
static int fsr_load(Vfs *v, char *err, size_t errlen) {
    if (v->people) return VU_OK;
    FsPeople *f = (FsPeople *)box_xcalloc(sizeof *f);
    FsRead r;
    int rc = VU_OK;
    for (int table = FST_PRINCIPALS; table <= FST_TENANTS && !rc; table++) {
        uint32_t want = (1u << fst_ncols(table)) - 1;
        if (table == FST_PRINCIPALS) want &= ~(1u << FST_PR_NAME);    /* names decide nothing */
        if (table == FST_POLICIES) want &= ~(1u << FST_PO_NAME);
        if (table == FST_TENANTS) want = 1u << FST_TE_ID | 1u << FST_TE_HOME | 1u << FST_TE_SUSPENDED;
        if ((rc = fst_read_begin(v, table, want, &r, err, errlen))) break;
        if (r.rows > FSR_MOST) { rc = vu_fail(err, errlen, VU_E_LIMIT, "file system: table '%s' has more than %u rows", fst_tab[table].name, FSR_MOST); break; }
        const size_t n = (size_t)r.rows + 1;
        if (table == FST_PRINCIPALS) f->principal = (FsPrincipal *)box_xcalloc(n * sizeof *f->principal);
        else if (table == FST_MEMBERS) f->member = (FsMember *)box_xcalloc(n * sizeof *f->member);
        else if (table == FST_POLICIES) f->policy = (FsPolicy *)box_xcalloc(n * sizeof *f->policy);
        else if (table == FST_RULES) f->rule = (FsRule *)box_xcalloc(n * sizeof *f->rule);
        else { f->tenant = (FsHouse *)box_xcalloc(n * sizeof *f->tenant); f->home = (uint64_t *)box_xcalloc(n * 16); }
        while (r.s && (rc = fst_read_next(&r, err, errlen)) > 0) for (uint64_t i = 0; i < r.got; i++) {
            const uint64_t row = r.at + i;
#define SMALL(c) (fst_u(&r, c, i) > 0xFFFFF ? 0xFFFFF : (int)fst_u(&r, c, i))      /* a number that has to be small; cut, it is still a wrong one */
            if (table == FST_PRINCIPALS) f->principal[f->nprincipal++] = (FsPrincipal){fst_u(&r, FST_PR_ID, i), fst_u(&r, FST_PR_TENANT, i), fst_u(&r, FST_PR_SIGNIN, i), row, SMALL(FST_PR_KIND), fst_u(&r, FST_PR_SUSPENDED, i) != 0};
            else if (table == FST_MEMBERS) f->member[f->nmember++] = (FsMember){fst_u(&r, FST_ME_MEMBER, i), fst_u(&r, FST_ME_OF, i), row, fst_i(&r, FST_ME_FROM, i), fst_i(&r, FST_ME_TO, i)};
            else if (table == FST_POLICIES) f->policy[f->npolicy++] = (FsPolicy){fst_u(&r, FST_PO_ID, i), fst_u(&r, FST_PO_TENANT, i), fst_u(&r, FST_PO_USES, i), row, fst_u(&r, FST_PO_ENABLED, i) != 0};
            else if (table == FST_TENANTS) f->tenant[f->ntenant++] = (FsHouse){fst_u(&r, FST_TE_ID, i), fst_u(&r, FST_TE_HOME, i), fst_u(&r, FST_TE_SUSPENDED, i) != 0};
            else f->rule[f->nrule++] = (FsRule){fst_u(&r, FST_RU_POLICY, i), fst_u(&r, FST_RU_ID, i), fst_u(&r, FST_RU_PRINCIPAL, i), fst_u(&r, FST_RU_BY, i), row, fst_i(&r, FST_RU_FROM, i), fst_i(&r, FST_RU_TO, i),
                                               (uint32_t)SMALL(FST_RU_EFFECT), (uint32_t)SMALL(FST_RU_MASK), (uint32_t)SMALL(FST_RU_REACH)};
#undef SMALL
        }
        fst_read_drop(&r);
    }
    if (!rc) {
        qsort(f->principal, f->nprincipal, sizeof *f->principal, fsr_by_id); qsort(f->policy, f->npolicy, sizeof *f->policy, fsr_by_id);
        qsort(f->member, f->nmember, sizeof *f->member, fsr_by_two); qsort(f->rule, f->nrule, sizeof *f->rule, fsr_by_two);
        qsort(f->tenant, f->ntenant, sizeof *f->tenant, fsr_by_id);
        for (uint32_t k = 0; k < f->ntenant; k++) { f->home[2 * (size_t)k] = f->tenant[k].home; f->home[2 * (size_t)k + 1] = f->tenant[k].id; }
        qsort(f->home, f->ntenant, 16, fsr_by_id);
        rc = fsr_check(f, v->st.s[FSS_NEXT], err, errlen);      /* with the ids of this transaction: fst_end */
    }
    if (!rc) rc = fsr_copy(f, err, errlen);
    if (rc) { fsr_free(f); return rc; }
    v->people = f;
    return VU_OK;
}

/* ================================================================ who somebody is */

static int fsr_in(const FsPeople *f, uint64_t id) { return fsr_find(f->in, f->nin, 8, id) != NULL; }
/* all groups and roles of this user, now. Kept until a membership begins or ends */
static int fsr_who(Vfs *v, uint64_t user, int64_t now, char *err, size_t errlen) {
    int rc = fsr_load(v, err, errlen);
    if (rc) return rc;
    FsPeople *f = v->people;
    if (f->nin && f->who == user && now >= f->since && now < f->until) return VU_OK;
    const FsPrincipal *me = fsr_principal(f, user);
    if (!me || me->kind != VFS_USER) return vu_fail(err, errlen, VU_E_PERM, "there is no user %llu", VU_U(user));
    uint8_t *seen = (uint8_t *)box_xcalloc((size_t)f->nprincipal + 1);
    uint32_t *list = (uint32_t *)box_xmalloc((size_t)f->nprincipal * 4), n = 0, step = 0;
    f->nin = 0; f->until = INT64_MAX;
    list[n++] = (uint32_t)(me - f->principal); seen[list[0]] = 1;
    for (uint32_t a = 0, end = 1; a < n && !rc; step++) {
        if (step > VFS_GROUPS_DEEP) { rc = FST_BAD("file system: more than %u groups in each other", VFS_GROUPS_DEEP); break; }
        for (; a < end; a++) {
            const uint64_t id = f->principal[list[a]].id;
            const FsMember *m = (const FsMember *)fsr_find(f->member, f->nmember, sizeof *f->member, id);
            for (; m && m < f->member + f->nmember && m->member == id; m++) {
                if (now < m->from) { if (m->from < f->until) f->until = m->from; continue; }
                if (now >= m->to) continue;
                if (m->to < f->until) f->until = m->to;
                const uint32_t k = (uint32_t)(fsr_principal(f, m->of) - f->principal);      /* fsr_check: it is there */
                if (!seen[k]) { seen[k] = 1; list[n++] = k; }
            }
        }
        end = n;
    }
    if (!rc) {
        free(f->in);
        f->in = (uint64_t *)box_xmalloc(((size_t)n + 1) * 8);
        for (uint32_t k = 0; k < n; k++) f->in[k] = f->principal[list[k]].id;
        f->in[n] = VFS_EVERYBODY;                                     /* nobody can be a member of it, so it is not in the list yet */
        qsort(f->in, (size_t)n + 1, 8, fsn_cmp_id);
        f->nin = n + 1; f->who = user; f->since = now;
    }
    free(seen); free(list);
    return rc;
}

/* ================================================================ what they may do */

typedef struct { uint16_t grant, limit, deny; } FsSum;
static const FsSum fsr_nothing = {0, VFS_ALL, 0};
static int fsr_add(const FsPeople *f, uint64_t policy, uint32_t reach, int64_t now, FsSum *s, char *err, size_t errlen) {
    if (!policy) return VU_OK;
    const FsPolicy *p = fsr_policy(f, policy);
    if (!p) return FST_BAD("file system: policy %llu is not there, so nobody may do anything here", VU_U(policy));
    if (!p->enabled) return VU_OK;
    const FsRule *x = (const FsRule *)fsr_find(f->rule, f->nrule, sizeof *f->rule, policy);
    for (; x && x < f->rule + f->nrule && x->policy == policy; x++) {
        if (!(x->reach & reach) || now < x->from || now >= x->to || !fsr_in(f, x->principal)) continue;
        switch (x->effect) {
        case VFS_GRANT: s->grant |= (uint16_t)x->mask; break;
        case VFS_LIMIT: s->limit &= (uint16_t)x->mask; break;
        case VFS_DENY: s->deny |= (uint16_t)x->mask; break;
        default: return FST_BAD("file system: rule %llu is damaged", VU_U(x->id));
        }
    }
    return VU_OK;
}
/* one step down. carry: what comes from above; afterwards what goes on to the entries of this one. here: what counts for itself */
static int fsr_step(const FsPeople *f, uint64_t policy, int own_grants, int64_t now, FsSum *carry, FsSum *here, char *err, size_t errlen) {
    if (own_grants) carry->grant = 0;                                 /* only GRANTs: nobody can get rid of a LIMIT or DENY from above */
    *here = *carry;
    const int rc = fsr_add(f, policy, VFS_THIS, now, here, err, errlen);
    return rc ? rc : fsr_add(f, policy, VFS_BELOW, now, carry, err, errlen);
}
/* THE DECISION. After fsr_who for this user. tenant: whose entry it is, 0: nobody's; only its own users and the administrator have any rights there. step: all folders from the top with a policy or own grants, then the entry */
static int fsr_right(const FsPeople *f, const FsNode *x, uint64_t tenant, const FsSum *here, const VcolSafeFsStep *step, uint32_t nstep, int64_t now, VfsWhy *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    const FsPrincipal *me = fsr_principal(f, f->who);
    out->who = x->owner == f->who ? VFS_OWNER : x->group && fsr_in(f, x->group) ? VFS_GROUP : VFS_OTHERS;
    const FsHouse *t = me && me->tenant ? fsr_tenant(f, me->tenant) : NULL;
    if (me && !me->suspended && (me->tenant ? t && !t->suspended : 1) && (me->tenant == tenant || me->id == VFS_ADMIN)) {
        out->cls = vfs_perm_class((int)x->mode, x->perm, (int)x->kind, out->who);
        out->grant = here->grant; out->limit = here->limit; out->deny = here->deny;
        out->right = (uint16_t)((out->cls | out->grant) & out->limit & ~out->deny);
    }
    const VcolSafeFsAsk a = {f->who, now, x->perm, x->owner, x->group, tenant, x->mode, x->kind, step, nstep};
    VcolSafeFsAnswer b;
    char why[300] = "";
    memset(&b, 0, sizeof b);
    const int no = vcol_safe_fs_right(f->safe, &a, &b, why, sizeof why);
    if (!no && b.right == out->right && b.cls == out->cls && b.grant == out->grant && b.limit == out->limit && b.deny == out->deny && b.who == (uint32_t)out->who) return VU_OK;
    memset(out, 0, sizeof *out);
    return vu_fail(err, errlen, VU_E_OTHER, "file system: the two checks of the rights do not agree, so nothing is allowed%s%s", no ? ": " : "", no ? why : "");
}

/* which of these entries of one folder are certainly NOT seen by who asks: a fast look at many before fsr_right is asked for each of the others. sum: what comes from the folder. It only ever takes away: a 1
 * decides nothing. Entries with rules of their own, with several names or with the letters of Linux always get a 1 */
static void fsr_seen(const FsPeople *f, const FsSum *sum, const FsNode *x, uint32_t n, uint8_t *can) {
    uint16_t cls[VFS_NODES_MOST];
    for (uint32_t k = 0; k < n; k++) {
        const int who = x[k].owner == f->who ? VFS_OWNER : x[k].group && fsr_in(f, x[k].group) ? VFS_GROUP : VFS_OTHERS;
        cls[k] = vfs_perm_class((int)x[k].mode, x[k].perm, (int)x[k].kind, who);
    }
    fk()->allow(cls, n, sum->grant, sum->limit, sum->deny, VFS_DISCOVER, can);
    for (uint32_t k = 0; k < n; k++) can[k] |= x[k].mode == VFS_LINUX || x[k].policy || x[k].marks & (FS_OWN_GRANTS | FS_SHARED);
}

/* ================================================================ changing the tables of rights. In a transaction for writing; what is in memory is read again by the next call */

static int fsr_put(Vfs *v, int table, FsRows *w, char *err, size_t errlen) {
    const int rc = fst_change(v, table, W5OP_APPEND, NULL, 0, w, err, errlen);
    fst_rows_free(w);
    v->st.s[FSS_RIGHTS]++;
    return rc;
}
static int fsr_drop(Vfs *v, int table, uint64_t row, char *err, size_t errlen) {
    v->st.s[FSS_RIGHTS]++;
    return fst_change(v, table, W5OP_APPEND, &row, 1, NULL, err, errlen);
}
static int fsr_set(Vfs *v, int table, uint32_t col, uint64_t row, uint64_t x, char *err, size_t errlen) {      /* one number */
    FsRows w;
    fst_rows_new(&w, &fst_tab[table].col[col], 1, 1);
    fst_set_u(&w, 0, 0, x);
    const int rc = fst_change(v, table, W5OP_UPDATE, &row, 1, &w, err, errlen);
    fst_rows_free(&w);
    v->st.s[FSS_RIGHTS]++;
    return rc;
}
/* a policy hangs on one entry more or less */
static int fsr_uses(Vfs *v, uint64_t policy, int more, char *err, size_t errlen) {
    if (!policy) return VU_OK;
    int rc = fsr_load(v, err, errlen);
    if (rc) return rc;
    FsPolicy *p = (FsPolicy *)(uintptr_t)fsr_policy(v->people, policy);
    if (!p || (more < 0 && !p->uses)) return FST_BAD("file system: policy %llu does not hang where it should", VU_U(policy));
    p->uses += (uint64_t)(int64_t)more;
    return fsr_set(v, FST_POLICIES, FST_PO_USES, p->row, p->uses, err, errlen);
}
static int fsr_policy_new(Vfs *v, const char *name, uint64_t tenant, uint64_t uses, uint64_t *id, char *err, size_t errlen) {
    FsRows w;
    const int rc = fst_id(v, id, err, errlen);
    if (rc) return rc;
    fst_rows_new(&w, fst_tab[FST_POLICIES].col, fst_ncols(FST_POLICIES), 1);
    fst_set_u(&w, FST_PO_ID, 0, *id); fst_set_b(&w, FST_PO_NAME, 0, name, strlen(name)); fst_set_u(&w, FST_PO_TENANT, 0, tenant); fst_set_u(&w, FST_PO_ENABLED, 0, 1); fst_set_u(&w, FST_PO_USES, 0, uses);
    return fsr_put(v, FST_POLICIES, &w, err, errlen);
}
static int fsr_rule_new(Vfs *v, uint64_t policy, const VfsRule *r, uint64_t by, uint64_t *id, char *err, size_t errlen) {
    FsRows w;
    const int rc = fst_id(v, id, err, errlen);
    if (rc) return rc;
    fst_rows_new(&w, fst_tab[FST_RULES].col, fst_ncols(FST_RULES), 1);
    fst_set_u(&w, FST_RU_ID, 0, *id); fst_set_u(&w, FST_RU_POLICY, 0, policy); fst_set_u(&w, FST_RU_PRINCIPAL, 0, r->principal); fst_set_u(&w, FST_RU_EFFECT, 0, (uint64_t)r->effect);
    fst_set_u(&w, FST_RU_MASK, 0, r->mask); fst_set_u(&w, FST_RU_REACH, 0, (uint64_t)r->reach); fst_set_i(&w, FST_RU_FROM, 0, r->from); fst_set_i(&w, FST_RU_TO, 0, r->to); fst_set_u(&w, FST_RU_BY, 0, by);
    return fsr_put(v, FST_RULES, &w, err, errlen);
}
#endif
