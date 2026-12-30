/* sql.c (tests): the commands of Vcol: SQL (sql_list.h), documents (doc_list.h) and keys (key_list.h). Every line is a command and what it must answer: columns with |, rows with ;, NULL as ~. "+3": three rows changed. "!text": an error with this in it.
 * sql [folder] [-v] [-f commands.sql: runs these, one a line, and shows the answers] */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "companion.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int bad, done, loud;
static const char *dir = ".";
/* a command of documents begins with {. Its answer without what is always the same: of a cursor the documents only, no "ok"; 5 int, 5L long, 5.0 double */
static char *doc(Vdb *d, const char *cmd) {
    char err[600] = ""; WJBuf r = {0}, b = {0};
    if (vdb_doc(d, cmd, strlen(cmd), &r, err, sizeof err)) { free(r.p); wjb_put(&b, "!", 1); wjb_put(&b, err, strlen(err) + 1); return (char *)b.p; }
    static const struct { const char *k; const char *end; } num[] = {{"{\"$numberInt\":\"", ""}, {"{\"$numberLong\":\"", "L"}, {"{\"$numberDouble\":\"", ""}};
    for (const char *p = (const char *)r.p; *p;) {
        int hit = 0;
        for (size_t z = 0; z < 3 && !hit; z++) if (!strncmp(p, num[z].k, strlen(num[z].k))) { p += strlen(num[z].k); const size_t n = strcspn(p, "\""); char t[64]; if (z == 2) snprintf(t, sizeof t, "%.10g", atof(p)); if (z == 2) { if (!strpbrk(t, ".en")) strcat(t, ".0"); wjb_put(&b, t, strlen(t)); } else wjb_put(&b, p, n); wjb_put(&b, num[z].end, strlen(num[z].end)); p += n + 2; hit = 1; }
        if (!hit) wjb_put(&b, p++, 1);
    }
    wjb_put(&b, "", 1); free(r.p);
    char *a = (char *)b.p, *q = strstr(a, ",\"ok\":1.0}"); if (q) strcpy(q, "}"); else if (!strcmp(a, "{\"ok\":1.0}")) strcpy(a, "{}");
    if (!strncmp(a, "{\"cursor\":{\"firstBatch\":", 24) && (q = strstr(a, ",\"id\":0L,\"ns\":"))) { char *e = strchr(q + 8, '}'); const size_t m = (size_t)(q - a) - 24; memmove(a, a + 24, m); char *w = a + m; if (e && e[1] == 0x2c) { *w = 0x20; memmove(w + 1, e + 1, strlen(e + 1) + 1); } else *w = 0; }
    return a;
}
/* a command of keys begins with >: words, "in quotes" with \\xHH. The answer: (5) a number, "text", ~ nothing, [ ] a list, { } a map, !an error */
static Vdb *kd1; static VdbKeys *ks; static VdbKeyConn *kc;
static const char *say(const char *p, WJBuf *b) {
    const char *e = strstr(p, "\r\n"), t = *p++; char w[64]; const long n = strtol(p, NULL, 10);
    if (t == '+') wjb_put(b, p, (uint64_t)(e - p)); else if (t == '-') { wjb_put(b, "!", 1); wjb_put(b, p, (uint64_t)(e - p)); }
    else if (t == ':') { snprintf(w, sizeof w, "(%.*s)", (int)(e - p), p); wjb_put(b, w, strlen(w)); }
    else if (t == ',') { wjb_put(b, "#", 1); wjb_put(b, p, (uint64_t)(e - p)); }
    else if (t == '_' || n < 0) wjb_put(b, "~", 1);
    else if (t == '$') { wjb_put(b, "\"", 1); for (long k = 0; k < n; k++) { const unsigned char c = (unsigned char)e[2 + k]; if (c < 32 || c > 126) { snprintf(w, sizeof w, "\\x%02x", c); wjb_put(b, w, 4); } else wjb_put(b, &c, 1); } wjb_put(b, "\"", 1); return e + 2 + n + 2; }
    else { const long m = t == '%' ? 2 * n : n; wjb_put(b, t == '%' ? "{" : "[", 1); e += 2; for (long k = 0; k < m; k++) { if (k) wjb_put(b, t == '%' && k % 2 ? ":" : ",", 1); e = say(e, b); } wjb_put(b, t == '%' ? "}" : "]", 1); return e; }
    return e + 2;
}
static int keys_open(int close) {
    char p[900], err[600]; VdbOpt o; memset(&o, 0, sizeof o); o.create = 1; VdbKeyOpt k; memset(&k, 0, sizeof k);
    if (kc) vdb_key_leave(kc);
    if (ks && vdb_key_close(ks, err, sizeof err)) { printf("keys: %s\n", err); return -1; }
    if (kd1) vdb_close(kd1, err, sizeof err);
    kc = NULL; ks = NULL; kd1 = NULL; if (close) return 0;
    snprintf(p, sizeof p, "%s/sql_test.vcol.keys.vcol", dir);
    if (vdb_open(p, &o, &kd1, err, sizeof err) || vdb_key_open(kd1, &k, &ks, err, sizeof err) || !(kc = vdb_key_connect(ks))) { printf("keys: %s\n", err); return -1; }
    return 0;
}
static char *key(const char *p) {
    static char w[64][2000]; const char *v[64]; uint64_t len[64]; uint32_t n = 0; char err[600] = ""; WJBuf r = {0}, b = {0};
    for (p++; *p && n < 64;) {
        while (*p == ' ') p++;
        if (!*p) break;
        const int in = *p == '"'; uint64_t m = 0; p += in;
        while (*p && *p != (in ? '"' : ' ') && m < 1990) if (*p == '\\' && p[1] == 'x') { char h[3] = {p[2], p[3], 0}; w[n][m++] = (char)strtol(h, NULL, 16); p += 4; } else w[n][m++] = *p++;
        p += in && *p; w[n][m] = 0; v[n] = w[n]; len[n++] = m;
    }
    if (!strcmp(w[0], "wait")) { usleep((useconds_t)atoi(w[1]) * 1000); return strdup("OK"); }
    if (!strcmp(w[0], "again")) return strdup(keys_open(0) ? "!" : "OK");      /* closed and opened */
    if (!kc && keys_open(0)) return strdup("!");
    vdb_key(kc, n, v, len, &r, err, sizeof err); wjb_put(&r, "\r\n\r\n", 5); say((const char *)r.p, &b); wjb_put(&b, "", 1); free(r.p);
    return (char *)b.p;
}
static char *answer(Vdb *d, const char *sql) {
    if (*sql == '{') return doc(d, sql);
    if (*sql == '>') return key(sql);
    VdbResult *r = NULL; char err[600] = ""; WJBuf b = {0};
    if (vdb_exec(d, sql, NULL, 0, NULL, &r, err, sizeof err)) { wjb_put(&b, "!", 1); wjb_put(&b, err, strlen(err) + 1); return (char *)b.p; }
    if (!vdb_result_cols(r)) { char t[40]; snprintf(t, sizeof t, "+%llu", (unsigned long long)vdb_result_changed(r)); wjb_put(&b, t, strlen(t)); }
    for (uint64_t k = 0; k < vdb_result_rows(r); k++) {
        if (k) wjb_put(&b, ";", 1);
        for (uint32_t z = 0; z < vdb_result_cols(r); z++) {
            const VdbCell *c = vdb_result_cell(r, k, z); char t[64]; if (z) wjb_put(&b, "|", 1);
            if (c->type == VDB_T_NULL) wjb_put(&b, "~", 1);
            else if (c->type == VDB_T_BOOL) wjb_put(&b, c->i ? "t" : "f", 1);
            else if (c->type == VDB_T_INT) { snprintf(t, sizeof t, "%lld", (long long)c->i); wjb_put(&b, t, strlen(t)); }
            else if (c->type == VDB_T_FLOAT) { snprintf(t, sizeof t, "%.10g", c->f); wjb_put(&b, t, strlen(t)); }
            else if (c->type == VDB_T_BYTES) for (uint64_t y = 0; y < c->n; y++) { snprintf(t, sizeof t, "%02x", (unsigned char)c->p[y]); wjb_put(&b, t, 2); }
            else wjb_put(&b, c->p, c->n);
        }
    }
    wjb_put(&b, "", 1); vdb_result_free(r);
    return (char *)b.p;
}
static void is(Vdb *d, const char *sql, const char *want) {
    char with[2][4000]; const char *at;                               /* @/: the folder of the test */
    for (int k = 0; (at = strstr(sql, "@/")) != NULL; k ^= 1) { snprintf(with[k], sizeof with[k], "%.*s%s%s", (int)(at - sql), sql, dir, at + 1); sql = with[k]; }
    char *a = answer(d, sql); done++;
    const int ok = !strcmp(want, "*") ? a[0] != '!' : want[0] == '!' ? a[0] == '!' && strstr(a, want + 1) != NULL : !strcmp(a, want);
    if (!ok) { bad++; printf("NO  %s\n    is     %s\n    wanted %s\n", sql, a, want); } else if (loud) printf("ok  %s\n    %s\n", sql, a);
    free(a);
}
/* the folder of the dump that the checks write: its files by their endings, then the folders if nothing else is in them */
static void sweep(const char *in, const char *pattern) { VuFile *f = NULL; uint32_t n = 0; char err[300]; if (!vu_list(in, pattern, &f, &n, err, sizeof err)) { for (uint32_t k = 0; k < n; k++) { char t[1300]; snprintf(t, sizeof t, "%s/%s", in, f[k].path); unlink(t); } vu_files_free(f, n); } }
static void dump_gone(const char *d) {
    static const char *const end[] = {"bson", "metadata.json"}; char t[1000];
    for (int k = 0; k < 2; k++) { char p[40]; snprintf(t, sizeof t, "%s/rtd/main", d); snprintf(p, sizeof p, "*.%s", end[k]); sweep(t, p); }
    snprintf(t, sizeof t, "%s/rtd/main", d); rmdir(t); snprintf(t, sizeof t, "%s/rtd", d); rmdir(t);
}
static void gone(const char *name) { char t[200]; snprintf(t, sizeof t, "%s*", name); sweep(dir, t); }      /* the file and what stands beside it, also from a run that was cut off */
static void files_gone(void) {                                        /* folders that the commands about archives and versions make */
    static const char *const in[] = {"sql_test.versions/", "sql_test.out/sub/", "sql_test.out/"}; char t[1000];
    for (size_t k = 0; k < sizeof in / sizeof *in; k++) { snprintf(t, sizeof t, "%s/%s", dir, in[k]); t[strlen(t) - 1] = 0; sweep(t, "*"); rmdir(t); }
}
static const char *const all[][2] = {
#include "sql_list.h"
#include "doc_list.h"
#include "key_list.h"
};
/* streams of changes. T in a command: the token of the answer before; an answer: what happened, the documents, and T@ for a token */
static char tok[200];
static void flow(Vdb *d, const char *cmd, const char *want) {
    char c[2000], *a, *o; const char *t = strstr(cmd, "'T'"); if (t) { snprintf(c, sizeof c, "%.*s{\"_data\":\"%s\"}%s", (int)(t - cmd), cmd, tok, t + 3); cmd = c; }
    char err[600] = ""; WJBuf r = {0}, b = {0};
    if (*cmd != '{') { a = answer(d, cmd); wjb_put(&b, a, strlen(a)); free(a); }
    else if (vdb_doc(d, cmd, strlen(cmd), &r, err, sizeof err)) { wjb_put(&b, "!", 1); wjb_put(&b, err, strlen(err)); }
    else {
        wjb_put(&r, "", 1); const char *z = strstr((char *)r.p, "postBatchResumeToken"); if (z && (z = strstr(z, "\"_data\":\""))) sscanf(z + 9, "%199[0-9a-z]", tok);
        for (const char *p = (char *)r.p; (p = strstr(p, "\"operationType\":\"")); ) {
            p += 17; const char *e = strstr(p, "\"operationType\":\""), *ns = strstr(p, "\"documentKey\":"), *k; if (!e) e = p + strlen(p);
            if (b.n) wjb_put(&b, " ", 1);
            wjb_put(&b, p, strcspn(p, "\""));
            if (ns && ns < e && (k = strstr(ns, "Int\":\""))) { wjb_put(&b, " ", 1); wjb_put(&b, k + 6, strcspn(k + 6, "\"")); }
            if ((k = strstr(p, "\"updateDescription\":")) && k < e) { wjb_put(&b, " ", 1); k += 20; const char *y = strstr(k, ",\"truncatedArrays"); wjb_put(&b, k, (uint64_t)(y - k)); }
            if ((k = strstr(p, "\"fullDocumentBeforeChange\":")) && k < e) wjb_put(&b, " before", 7);
            if ((k = strstr(p, "\"to\":")) && k < e) { wjb_put(&b, " ", 1); wjb_put(&b, k + 5, strcspn(k + 5, "}") + 1); }
        }
    }
    wjb_put(&b, "", 1); free(r.p); o = (char *)b.p; done++;
    const int ok = want[0] == '!' ? o[0] == '!' && strstr(o, want + 1) != NULL : !strcmp(o, want);
    if (!ok) { bad++; printf("NO  %s\n    is     %s\n    wanted %s\n", cmd, o, want); } else if (loud) printf("ok  %s\n    %s\n", cmd, o);
    free(o);
}
#define FLOW(c, more) "{\"aggregate\":" c ",\"pipeline\":[{\"$changeStream\":{" more "}}],\"cursor\":{}}"
static Vdb *streams(Vdb *d, const char *p, const VdbOpt *o) {
    char err[600] = "";
    flow(d, FLOW("1", ""), "!no collection of this database keeps its changes"); flow(d, "{\"create\":\"c\"}", ""); flow(d, FLOW("\"c\"", ""), "!does not keep its changes");
    flow(d, "{\"collMod\":\"c\",\"changeStreamPreAndPostImages\":{\"enabled\":true}}", ""); flow(d, FLOW("\"c\"", ""), "");
    flow(d, "{\"insert\":\"c\",\"documents\":[{\"_id\":1,\"a\":1,\"b\":{\"x\":1,\"y\":[2]}},{\"_id\":2}]}", "");
    flow(d, "{\"update\":\"c\",\"updates\":[{\"q\":{\"_id\":1},\"u\":{\"$set\":{\"b.x\":\"s\"},\"$unset\":{\"a\":1}}}]}", "");
    flow(d, "{\"update\":\"c\",\"updates\":[{\"q\":{\"_id\":1},\"u\":{\"$set\":{\"b.x\":\"s\"}}}]}", "");
    flow(d, "{\"delete\":\"c\",\"deletes\":[{\"q\":{\"_id\":2},\"limit\":1}]}", "");
    flow(d, FLOW("\"c\"", "\"resumeAfter\":'T'"), "insert 1 insert 2 update 1 {\"updatedFields\":{\"b.x\":\"s\"},\"removedFields\":[\"a\"] delete 2"); flow(d, FLOW("\"c\"", "\"startAfter\":'T'"), "");
    flow(d, "INSERT INTO c (_id, doc) VALUES ('3', '{\"s\":true}')", "+1"); flow(d, "UPDATE c SET doc = '{\"s\":false}' WHERE _id = '3'", "+1"); flow(d, "DELETE FROM c WHERE _id = '3'", "+1");
    flow(d, FLOW("\"c\"", "\"resumeAfter\":'T',\"fullDocumentBeforeChange\":\"whenAvailable\""), "insert 3 update 3 {\"updatedFields\":{\"s\":false},\"removedFields\":[] before delete 3 before");
    flow(d, "BEGIN", "+0"); flow(d, "INSERT INTO c (_id, doc) VALUES ('4', '{}')", "+1"); flow(d, "ROLLBACK", "+0"); flow(d, FLOW("\"c\"", "\"resumeAfter\":'T'"), "");
    flow(d, "BEGIN", "+0"); flow(d, "INSERT INTO c (_id, doc) VALUES ('5', '{}')", "+1"); flow(d, "INSERT INTO c (_id, doc) VALUES ('6', '{}')", "+1"); flow(d, "DELETE FROM c WHERE _id = '5'", "+1"); flow(d, "COMMIT", "+0"); flow(d, FLOW("\"c\"", "\"resumeAfter\":'T'"), "insert 5 insert 6 delete 5");
    flow(d, "{\"create\":\"e\",\"changeStreamPreAndPostImages\":{\"enabled\":true}}", ""); flow(d, "{\"insert\":\"e\",\"documents\":[{\"_id\":1}]}", ""); flow(d, "{\"create\":\"n\"}", ""); flow(d, "{\"insert\":\"n\",\"documents\":[{\"_id\":1}]}", "");
    char at[200]; memcpy(at, tok, sizeof at); flow(d, FLOW("\"c\"", "\"resumeAfter\":'T'"), ""); memcpy(tok, at, sizeof at); flow(d, FLOW("1", "\"resumeAfter\":'T'"), "insert 1");
    flow(d, "{\"aggregate\":\"c\",\"pipeline\":[{\"$changeStream\":{\"startAtOperationTime\":{\"$timestamp\":{\"t\":1,\"i\":1}}}}],\"cursor\":{}}", "!no longer kept");
    flow(d, "{\"aggregate\":\"c\",\"pipeline\":[{\"$changeStream\":{}},{\"$sort\":{\"_id\":1}}],\"cursor\":{}}", "!only $match"); flow(d, "{\"aggregate\":\"c\",\"pipeline\":[{\"$match\":{}},{\"$changeStream\":{}}],\"cursor\":{}}", "!");
    flow(d, FLOW("\"c\"", "\"resumeAfter\":{\"_data\":\"xx\"}"), "!no token"); flow(d, FLOW("\"c\"", "\"zzz\":1"), "!'zzz' is not supported");
    /* old changes go, but for the newest: who waits stands there */
    memcpy(at, tok, sizeof at); flow(d, FLOW("\"e\"", ""), ""); flow(d, "{\"collMod\":\"system.changes\",\"index\":{\"name\":\"wt_1\",\"expireAfterSeconds\":0}}", ""); usleep(3000);
    vdb_close(d, err, sizeof err); if (vdb_open(p, o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err)) { printf("cannot open: %s\n", err); exit(1); }
    flow(d, "{\"insert\":\"e\",\"documents\":[{\"_id\":2}]}", ""); flow(d, "SELECT count(*) FROM main.\"system.changes\"", "2"); flow(d, FLOW("\"e\"", "\"resumeAfter\":'T'"), "insert 2");
    memcpy(tok, "01", 2); flow(d, FLOW("\"e\"", "\"resumeAfter\":'T'"), "!no longer kept");
    char *a = vdb_address(p, "main", "e"); uint64_t row = 0; W5Op del; memset(&del, 0, sizeof del); del.op = W5OP_DELETE; del.rows = &row; del.nrows = 1; W5Write w; w5_write_defaults(&w); done++;
    if (!w5_apply(a, &del, 1, &w, err, sizeof err) || !strstr(err, "keeps its changes")) { bad++; printf("NO  a write to the address of a collection that keeps its changes: %s\n", err); }
    free(a); flow(d, FLOW("\"e\"", ""), "");
    flow(d, "{\"renameCollection\":\"main.e\",\"to\":\"main.f\"}", ""); flow(d, FLOW("\"e\"", "\"resumeAfter\":'T'"), "rename {\"db\":\"main\",\"coll\":\"f\"} invalidate");
    flow(d, "{\"drop\":\"f\"}", ""); flow(d, FLOW("\"e\"", "\"resumeAfter\":'T'"), "drop invalidate");
    flow(d, "{\"collMod\":\"c\",\"changeStreamPreAndPostImages\":{\"enabled\":false}}", ""); flow(d, "{\"insert\":\"c\",\"documents\":[{\"_id\":9}]}", ""); flow(d, FLOW("1", "\"resumeAfter\":'T'"), "");
    return d;
}
/* programs: partitions, a file from elsewhere, one that is damaged or gone, other handles, the calls for tools */
static void conf(const char *name) {
    char c[900]; snprintf(c, sizeof c, "%s/%s", dir, name);
#ifdef _WIN32
    _putenv_s("VCOL_CONFIG_DIR", c);
#else
    setenv("VCOL_CONFIG_DIR", c, 1);
#endif
}
static void want(const char *what, int rc, const char *is, const char *part) { done++; if (part[0] == '!' ? rc && strstr(is, part + 1) : !rc && strstr(is, part)) return; bad++; printf("NO  %s: %d %s\n    wanted %s\n", what, rc, is, part); }
static Vdb *again(Vdb *d, const char *p, const VdbOpt *o) { char err[600] = ""; if (d) vdb_close(d, err, sizeof err); d = NULL; if (vdb_open(p, o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err)) { printf("cannot open: %s\n", err); exit(1); } return d; }
static void swap_file(const char *a, const char *b, int flip) {       /* a -> b; flip: with one byte changed */
    size_t n; uint8_t *x = co_slurp(a, &n); if (x && flip > 0 && (size_t)flip <= n) x[flip - 1] ^= 1;
    if (x) co_spill(b, x, n);
    free(x);
}
static int steps = -1;                                                /* how many more, -1: all */
static int step(void *who, Vdb *d) { char e[200]; if (steps >= 0 && !steps--) return 1; vdb_code_state(d, (WJBuf *)who, e, sizeof e); wjb_put((WJBuf *)who, "\n", 1); return 0; }
static Vdb *programs(Vdb *d, const char *p, const VdbOpt *o) {
    WJBuf seen = {0};
    char err[600] = "", q[900], keep[900]; WJBuf b = {0}; Vdb *e = NULL; snprintf(q, sizeof q, "%s/sql_test.qvcol", dir); snprintf(keep, sizeof keep, "%s/sql_conf.keep", dir);
    is(d, "CREATE TABLE log (n int, what text)", "+0");
    int32_t day[] = {1, 2, 101}, v[] = {1, 2, 3}; W5In in[2]; memset(in, 0, sizeof in);
    for (int k = 0; k < 2; k++) { in[k].name = (const uint8_t *)(k ? "v" : "d"); in[k].name_len = 1; in[k].kind = W5I_NUMBERS; in[k].rows = 3; in[k].values = k ? (void *)v : (void *)day; in[k].nk = 'i'; in[k].nw = 4; }
    VdbTable t; memset(&t, 0, sizeof t); t.name = "p"; t.cols = in; t.ncols = 2; t.storage = "{\"layout\":\"partitioned\",\"by\":\"d\",\"kind\":\"range\",\"step\":100}"; t.block.form = VDB_SQL; t.block.outer = VDB_TABLE; t.block.inner = VDB_BOTH;
    want("a table with partitions", vdb_create(d, &t, err, sizeof err), err, "");
    is(d, "CREATE TRIGGER pt BEFORE INSERT OR UPDATE ON p BEGIN SET NEW.v = NEW.v * 10; END", "+0");
    is(d, "CREATE TRIGGER pa AFTER INSERT OR UPDATE OR DELETE ON p BEGIN INSERT INTO log VALUES (1, coalesce(OLD.v::text, '-') || ' ' || coalesce(NEW.v::text, '-')); END", "+0");
    is(d, "CREATE TRIGGER ps AFTER INSERT OR UPDATE OR DELETE ON p FOR EACH STATEMENT BEGIN INSERT INTO log VALUES (2, 'once'); END", "+0");
    is(d, "INSERT INTO p VALUES (5, 5), (205, 6) RETURNING *", "5|50;205|60");
    is(d, "UPDATE p SET v = v + 1 WHERE d IN (1, 101, 205) RETURNING *", "1|20;101|40;205|610");
    is(d, "DELETE FROM p WHERE d < 100", "+3");
    is(d, "SELECT * FROM p ORDER BY d", "101|40;205|610");
    is(d, "SELECT what FROM log WHERE n = 1 ORDER BY 1", "- 50;- 60;1 20;2 -;20 -;3 40;50 -;60 610");
    is(d, "SELECT count(*) FROM log WHERE n = 2", "3");
    char part[200] = ""; if (!vdb_parts(d, "p", &b, err, sizeof err)) { wjb_put(&b, "", 1); sscanf((char *)b.p, "[{\"name\":\"%190[^\"]", part); } b.n = 0;
    snprintf(keep, sizeof keep, "CREATE TRIGGER x AFTER INSERT ON \"%s\" BEGIN NULL; END", part); is(d, keep, "!is a partition"); snprintf(keep, sizeof keep, "%s/sql_conf.keep", dir);
    /* not around the triggers: neither a part of the table nor the whole */
    char *a = vdb_address(p, "main", "p"); uint64_t row = 0; W5Op del; memset(&del, 0, sizeof del); del.op = W5OP_DELETE; del.rows = &row; del.nrows = 1; W5Write w; w5_write_defaults(&w); err[0] = 0;
    want("a write to the address of a table with triggers", w5_apply(a, &del, 1, &w, err, sizeof err), err, "!"); free(a);
    /* keys are a table as well */
    for (int k = 0; k < 2; k++) {
        const char *set[] = {"SET", "k", k ? "w" : "v"}; const uint64_t n[] = {3, 1, 1}; VdbKeyOpt ko; memset(&ko, 0, sizeof ko); VdbKeys *s = NULL; VdbKeyConn *c;
        e = again(NULL, p, o); want("keys", vdb_key_open(e, &ko, &s, err, sizeof err), err, ""); c = s ? vdb_key_connect(s) : NULL; b.n = 0;
        if (c) { const int rc = vdb_key(c, 3, set, n, &b, err, sizeof err); wjb_put(&b, "", 1); want("SET", rc < 0 ? rc : 0, rc < 0 ? err : (char *)b.p, "OK"); vdb_key_leave(c); want("the keys are closed", vdb_key_close(s, err, sizeof err), err, ""); }
        vdb_close(e, err, sizeof err);
        if (!k) { is(d, "CREATE TRIGGER kt AFTER INSERT ON db0.keys BEGIN NULL; END", "!AFTER COMMIT"); is(d, "CREATE TRIGGER kt AFTER COMMIT OF INSERT OR UPDATE ON db0.keys BEGIN INSERT INTO main.log VALUES (3, 'key'); END", "+0"); }
    }
    is(d, "SELECT count(*) FROM log WHERE n = 3", "1"); vdb_use(d, "db0", err, sizeof err); is(d, "SHOW TRIGGERS", "trigger|kt|keys|on"); is(d, "DROP TRIGGER kt", "+0"); vdb_use(d, "main", err, sizeof err);
    /* another handle sees what is new */
    e = again(NULL, p, o); is(d, "CREATE FUNCTION one() RETURNS int BEGIN RETURN 1; END", "+0"); is(e, "SELECT one()", "1"); is(d, "CREATE OR REPLACE FUNCTION one() RETURNS int BEGIN RETURN 2; END", "+0"); is(e, "SELECT one()", "2");
    vdb_close(e, err, sizeof err);
    /* the calls for tools */
    b.n = 0; want("list", vdb_code_list(d, 0, &b, err, sizeof err), err, ""); wjb_put(&b, "", 1); long long rev = -1; sscanf((char *)b.p, "{\"revision\":%lld", &rev); want("list", 0, (char *)b.p, "\"name\":\"one\""); want("list", 0, (char *)b.p, "\"approved\":true");
    want("put, too old", vdb_code_put(d, "CREATE OR REPLACE FUNCTION one() RETURNS int BEGIN RETURN 3; END", rev - 1, err, sizeof err), err, "!changed meanwhile"); want("put", vdb_code_put(d, "CREATE OR REPLACE FUNCTION one() RETURNS int BEGIN RETURN 3; END", rev, err, sizeof err), err, "");
    is(d, "SELECT one()", "3"); want("put, wrong", vdb_code_put(d, "CREATE FUNCTION o2() RETURNS int BEGIN\n  RETURN zz; END", -1, err, sizeof err), err, "!line 2, column 10"); want("drop", vdb_code_drop(d, "function", "zork", -1, err, sizeof err), err, "!there is no function");
    b.n = 0; want("check", vdb_code_check("CREATE FUNCTION o2() RETURNS int BEGIN\n  RETURN zz; END", &b, err, sizeof err), err, ""); wjb_put(&b, "", 1); want("check", 0, (char *)b.p, "{\"ok\":false,\"line\":2,\"column\":10,\"length\":2,"); b.n = 0; want("check", vdb_code_check("CREATE FUNCTION o2() RETURNS int BEGIN RETURN 1; END", &b, err, sizeof err), err, ""); wjb_put(&b, "", 1); want("check", 0, (char *)b.p, "\"ok\":true,\"kind\":\"function\"");
    /* a backup takes them along */
    char back[1000], two[1000]; snprintf(two, sizeof two, "%s/sql_test.two.vcol", dir); snprintf(back, sizeof back, "%s/sql_test.back.vcol", dir); want("backup", vdb_backup(p, back, err, sizeof err), err, ""); e = again(NULL, back, o); is(e, "SELECT one()", "3"); is(e, "UPDATE p SET v = 7 WHERE d = 101 RETURNING v", "70"); vdb_close(e, err, sizeof err);
    /* and so does one database that goes into another file, or comes from there */
    snprintf(back, sizeof back, "%s/sql_test.one.vcol", dir); is(d, "CREATE DATABASE extra", "+0"); want("detach", vdb_db_detach(d, "main", back, 1, err, sizeof err), err, ""); e = again(NULL, back, o); is(e, "SELECT one()", "3"); is(e, "UPDATE p SET v = 7 WHERE d = 101 RETURNING v", "70"); vdb_close(e, err, sizeof err);
    want("attach", vdb_db_attach(d, back, "main", "two", err, sizeof err), err, ""); is(d, "UPDATE two.p SET v = 8 WHERE d = 101 RETURNING v", "80"); vdb_use(d, "two", err, sizeof err); is(d, "SHOW TRIGGERS", "trigger|pt|p|on;trigger|pa|p|on;trigger|ps|p|on"); is(d, "SELECT one()", "3"); vdb_use(d, "main", err, sizeof err);
    want("detach", vdb_db_detach(d, "two", two, 0, err, sizeof err), err, ""); e = NULL; want("open", vdb_open(two, o, &e, err, sizeof err) || vdb_use(e, "two", err, sizeof err), err, ""); if (e) is(e, "UPDATE p SET v = 9 WHERE d = 101 RETURNING v", "90"); vdb_close(e, err, sizeof err);
    /* step by step */
    is(d, "CREATE PROCEDURE steps(OUT x int) BEGIN DECLARE t text = 'a\"b';\n  SET x = 1;\n  FOR r IN SELECT n FROM log WHERE n = 3 LOOP\n    SET x = x + r.n; END LOOP; SET x = one() * x; END", "+0");
    seen.n = 0; vdb_code_watch(d, step, &seen); is(d, "CALL steps(NULL)", "12"); wjb_put(&seen, "", 1);
    want("steps", 0, (char *)seen.p, "\"line\":4,\"column\":5,\"values\":{\"x\":1,\"t\":\"a\\\"b\",\"r\":{\"n\":3}}}]"); want("steps", 0, (char *)seen.p, "[{\"kind\":\"function\",\"name\":\"one\",\"line\":1,\"column\":52,\"values\":{}},{\"kind\":\"procedure\",\"name\":\"steps\",\"line\":4,");
    steps = 3; is(d, "CALL steps(NULL)", "!stopped"); steps = -1; vdb_code_watch(d, NULL, NULL); is(d, "CALL steps(NULL)", "12"); is(d, "DROP PROCEDURE steps", "+0"); free(seen.p);
    /* on another computer: read, but nothing runs until it is approved */
    conf("sql_conf2"); d = again(d, p, o); is(d, "SELECT count(*) FROM p", "2"); is(d, "SELECT one()", "!approved on this computer"); is(d, "DELETE FROM p", "!approved on this computer"); is(d, "CREATE FUNCTION y() RETURNS int BEGIN RETURN 1; END", "!approved on this computer"); is(d, "SHOW FUNCTIONS", "function|one|~|not approved"); is(d, "INSERT INTO log VALUES (9, 'x')", "+1");
    want("approve something else", vdb_code_approve(d, "00", err, sizeof err), err, "!look again"); b.n = 0; char h[65] = ""; if (!vdb_code_list(d, 1, &b, err, sizeof err)) { wjb_put(&b, "", 1); const char *z = strstr((char *)b.p, "\"hash\":\""); if (z) sscanf(z + 8, "%64[0-9a-f]", h); }
    want("approve", vdb_code_approve(d, h, err, sizeof err), err, ""); is(d, "SELECT one()", "3"); is(d, "DELETE FROM p WHERE d = 205", "+1");
    /* damaged, exchanged, gone */
    char text[1200]; swap_file(q, keep, 0);
    for (int k = 1; k < 400; k += 37) { swap_file(keep, q, k); d = again(d, p, o); snprintf(text, sizeof text, "byte %d", k); a = answer(d, "SELECT one()"); done++; if (strcmp(a, "3")) { bad++; printf("NO  %s: %s\n", text, a); } free(a); }      /* its repair bytes put it right; more damage than that: programs.c */
    swap_file(keep, q, 0); is(d, "SELECT one()", "3"); co_gone(q); is(d, "DELETE FROM p", "!their file is missing"); is(d, "SELECT one()", "!there is no function"); is(d, "SELECT count(*) FROM p", "1"); swap_file(keep, q, 0); is(d, "DROP TRIGGER pt", "+0"); is(d, "DROP TRIGGER pa", "+0"); is(d, "DROP TRIGGER ps", "+0"); co_gone(q); is(d, "DELETE FROM p", "+1"); unlink(keep);
    vdb_close(d, err, sizeof err); (gone("sql_test."), gone("Config.vcol")); d = again(NULL, p, o); free(b.p);
    conf("sql_conf"); return d;
}
/* ---- users, roles and what they may do. No: refused, and the answer names it */
static void as(Vdb *d, const char *who) { char err[300] = ""; want("as", vdb_as(d, who, err, sizeof err), err, ""); }
static void keyed(VdbKeyConn *c, const char *cmd, const char *want_) {      /* words with spaces between; want_ is a part of the answer */
    char t[300], err[600] = "", *a[12]; uint32_t n = 0; WJBuf o = {0}; snprintf(t, sizeof t, "%s", cmd); for (char *w = strtok(t, " "); w && n < 12; w = strtok(NULL, " ")) a[n++] = w;
    const int rc = vdb_key(c, n, (const char *const *)a, NULL, &o, err, sizeof err); wjb_put(&o, "", 1); want(cmd, rc, (const char *)o.p, want_); free(o.p);
}
static Vdb *rights(Vdb *d, const char *p, const VdbOpt *o) {
    char err[600] = "", two[1000]; VdbKeys *k = NULL; VdbKeyConn *c; Vdb *e;
    is(d, "CREATE TABLE a (id int PRIMARY KEY, v int)", "+0"); is(d, "CREATE TABLE b (id int PRIMARY KEY, v int)", "+0"); is(d, "INSERT INTO a VALUES (1, 10), (2, 20)", "+2"); is(d, "INSERT INTO b VALUES (1, 1)", "+1");
    is(d, "{\"create\":\"c\"}", "{}"); is(d, "{\"insert\":\"c\",\"documents\":[{\"_id\":1,\"x\":1}]}", "{\"n\":1}"); is(d, "{\"create\":\"cap\",\"capped\":true,\"size\":100000,\"max\":2}", "{}");
    is(d, "CREATE FUNCTION f() RETURNS int BEGIN RETURN (SELECT v FROM b LIMIT 1); END", "+0"); is(d, "CREATE PROCEDURE q(n int) BEGIN INSERT INTO b VALUES (n, n); END", "+0"); is(d, "CREATE TRIGGER t AFTER INSERT ON a BEGIN UPDATE b SET v = v + 1 WHERE id = 1; END", "+0");
    is(d, "CREATE USER ann ACCOUNT '1000' KEY 'AB:CD' PASSWORD 'correct horse'", "+0"); is(d, "CREATE USER ben KEY 'EF:01' PASSWORD 'battery staple'", "+0"); is(d, "CREATE ROLE clerk", "+0"); is(d, "CREATE ROLE boss", "+0"); is(d, "CREATE USER chief KEY 'FF' PASSWORD 'the chief here'", "+0");
    is(d, "CREATE USER ann", "!already"); is(d, "CREATE USER x PASSWORD 'short'", "!at least 8"); is(d, "CREATE USER x KEY 'ab:cd'", "!belongs to user 'ann'"); is(d, "CREATE ROLE public", "!everybody");
    is(d, "GRANT select ON a TO clerk", "+0"); is(d, "GRANT clerk TO ann", "+0"); is(d, "GRANT insert ON TABLE a TO ann", "+0"); is(d, "GRANT select ON b TO nobody", "!no user or role"); is(d, "GRANT fly ON b TO ann", "!no right"); is(d, "GRANT create ON b TO ann", "!on a database"); is(d, "GRANT all ON * TO chief", "+0"); is(d, "GRANT grant ON * TO chief", "+0");
    is(d, "SHOW GRANTS", "clerk|table|main.a|select;ann|table|main.a|insert;chief|all|~|select, insert, update, delete, create, alter, drop, execute, grant"); is(d, "SHOW ROLES", "clerk||;boss||"); is(d, "SHOW GRANTS FOR ann", "ann|table|main.a|insert");
    /* off: nobody is asked */
    as(d, "key:EF:01"); is(d, "SELECT v FROM b", "1"); is(d, "SHOW RIGHTS", "off|key EF:01"); as(d, NULL);
    is(d, "SET RIGHTS maybe", "!SET RIGHTS off"); is(d, "SET RIGHTS = 'network'", "+0");
    is(d, "SELECT v FROM b", "1");                                    /* who owns the file */
    as(d, "key:ab:cd"); is(d, "SELECT CURRENT_USER", "ann"); is(d, "SELECT current_user()", "ann"); is(d, "SELECT v FROM a ORDER BY id", "10;20"); is(d, "SELECT count(*) FROM a", "2");
    is(d, "SELECT v FROM b", "!ann has no right to select 'b'"); is(d, "SELECT count(*) FROM b", "!no right"); is(d, "SELECT a.v FROM a WHERE EXISTS (SELECT 1 FROM b)", "!no right"); is(d, "SELECT (SELECT max(v) FROM b)", "!no right"); is(d, "WITH x AS (SELECT * FROM b) SELECT * FROM x", "!no right"); is(d, "SELECT * FROM a JOIN b ON a.id = b.id", "!no right"); is(d, "TABLE b", "!no right"); is(d, "SELECT * FROM nothing", "!no table"); is(d, "EXPLAIN SELECT * FROM b", "!no right");
    is(d, "INSERT INTO a VALUES (3, 30)", "+1");                      /* the trigger changes b with all rights */
    is(d, "INSERT INTO b VALUES (9, 9)", "!no right to insert 'b'"); is(d, "INSERT INTO a SELECT id + 50, v FROM b", "!no right to select"); is(d, "UPDATE a SET v = 1", "!no right to update 'a'"); is(d, "DELETE FROM a", "!no right to delete"); is(d, "TRUNCATE a", "!no right to delete"); is(d, "INSERT INTO a VALUES (3, 1) ON CONFLICT (id) DO UPDATE SET v = 0", "!no right to update");
    is(d, "MERGE INTO a USING (SELECT 1 AS id) s ON a.id = s.id WHEN MATCHED THEN DELETE", "!no right to delete"); is(d, "CREATE TABLE n (x int)", "!no right to create in database 'main'"); is(d, "SELECT * INTO n FROM a", "!no right to create"); is(d, "ALTER TABLE a ADD COLUMN z int", "!no right to alter 'a'"); is(d, "ALTER TABLE a RENAME TO z", "!no right to alter"); is(d, "CREATE UNIQUE INDEX i ON a (v)", "!no right to alter"); is(d, "DROP TABLE a", "!no right to drop");
    is(d, "CREATE DATABASE n", "!no right to create in this file"); is(d, "DROP DATABASE main", "!no right to drop"); is(d, "VACUUM", "!no right to alter"); is(d, "OPTIMIZE TABLE a", "!no right to alter"); is(d, "CREATE VIEW w AS SELECT * FROM a", "!no right to create"); is(d, "SHOW VERSIONS FROM b", "!no right to select"); is(d, "DROP VERSIONS OF a", "!no right to alter");
    is(d, "CREATE FUNCTION g() RETURNS int BEGIN RETURN 1; END", "!no right to grant"); is(d, "DROP TRIGGER t", "!no right to grant"); is(d, "ALTER TRIGGER t DISABLE", "!no right to grant"); is(d, "SHOW CREATE FUNCTION f", "!no right to grant"); is(d, "SELECT f()", "!no right to execute 'f'"); is(d, "CALL q(5)", "!no right to execute 'q'");
    is(d, "GRANT select ON b TO ann", "!no right to grant"); is(d, "GRANT boss TO ann", "!no right to grant"); is(d, "SET RIGHTS off", "!no right to grant"); is(d, "CREATE USER z", "!no right to grant"); is(d, "DROP USER ben", "!no right to grant"); is(d, "ALTER USER ann PASSWORD '12345678'", "!no right to grant"); is(d, "SHOW USERS", "!right to grant"); is(d, "SHOW GRANTS", "clerk|table|main.a|select;ann|table|main.a|insert"); is(d, "SHOW GRANTS FOR ann", "ann|table|main.a|insert"); is(d, "SHOW GRANTS FOR clerk", "clerk|table|main.a|select"); is(d, "SHOW GRANTS FOR boss", "!right to grant"); is(d, "SHOW GRANTS FOR ben", "!right to grant"); is(d, "SHOW GRANTS FOR nobody", "!right to grant"); is(d, "SHOW ROLES", "!right to grant"); is(d, "LOGIN ann PASSWORD 'correct horse'", "!no logins");
    is(d, "{\"find\":\"c\"}", "!no right to select 'c'"); is(d, "{\"count\":\"c\"}", "!no right"); is(d, "{\"aggregate\":\"c\",\"pipeline\":[]}", "!no right"); is(d, "{\"aggregate\":\"cap\",\"pipeline\":[{\"$lookup\":{\"from\":\"c\",\"localField\":\"x\",\"foreignField\":\"x\",\"as\":\"y\"}}]}", "!no right"); is(d, "{\"insert\":\"c\",\"documents\":[{\"_id\":2}]}", "!no right to insert 'c'"); is(d, "{\"insert\":\"new\",\"documents\":[{\"_id\":2}]}", "!no right to create"); is(d, "{\"update\":\"c\",\"updates\":[{\"q\":{},\"u\":{\"$set\":{\"x\":2}}}]}", "!no right"); is(d, "{\"delete\":\"c\",\"deletes\":[{\"q\":{},\"limit\":0}]}", "!no right"); is(d, "{\"drop\":\"c\"}", "!no right to drop"); is(d, "{\"dropDatabase\":1}", "!no right to drop");
    { WJBuf w = {0}; want("programs", vdb_code_list(d, 0, &w, err, sizeof err), err, ""); want("programs", vdb_code_list(d, 1, &w, err, sizeof err), err, "!no right to grant"); want("put", vdb_code_put(d, "CREATE FUNCTION z() RETURNS int BEGIN RETURN 1; END", -1, err, sizeof err), err, "!no right to grant"); want("drop", vdb_code_drop(d, "function", "f", -1, err, sizeof err), err, "!no right to grant"); w.n = 0; free(w.p); }
    want("rows", vdb_rows(d, "b", err, sizeof err) < 0 ? VU_E_PERM : 0, err, "!no right"); want("may", vdb_may(d, "a", VDB_MAY_SELECT | VDB_MAY_INSERT, err, sizeof err), err, ""); want("may", vdb_may(d, "a", VDB_MAY_SELECT | VDB_MAY_DROP, err, sizeof err), err, "!no right to drop 'a'"); want("may", vdb_may(d, "b", 0, err, sizeof err), err, "");
    snprintf(two, sizeof two, "%s/sql_test.r.vcol", dir); want("detach", vdb_db_detach(d, "main", two, 1, err, sizeof err), err, "!no right to select"); want("plain", vdb_to_plain(d, "b", two, err, sizeof err), err, "!no right to select");
    /* one who is not known, and PUBLIC */
    as(d, "key:99"); is(d, "SELECT v FROM a", "!is no user of this file"); is(d, "SHOW TABLES", "!no right to use"); is(d, "SHOW DATABASES", "!no right to use"); is(d, "SELECT 1", "1");
    as(d, NULL); is(d, "GRANT select ON a TO PUBLIC", "+0"); as(d, "key:99"); is(d, "SELECT count(*) FROM a", "3"); is(d, "SELECT current_user", "key 99"); as(d, NULL); is(d, "REVOKE select ON a FROM PUBLIC", "+0"); as(d, "key:99"); is(d, "SELECT v FROM a", "!no right");
    /* more rights, and fewer */
    as(d, "key:FF"); is(d, "GRANT execute ON FUNCTION f TO ann", "+0"); is(d, "GRANT all ON PROCEDURE q TO clerk", "+0"); is(d, "GRANT update, delete ON a TO clerk", "+0"); is(d, "GRANT clerk TO boss", "+0"); is(d, "GRANT boss TO ben", "+0"); is(d, "GRANT insert, select ON c TO ann", "+0"); is(d, "GRANT insert ON cap TO ann", "+0");
    as(d, "key:AB:CD"); is(d, "SELECT f()", "2"); is(d, "CALL q(5)", "+0"); is(d, "UPDATE a SET v = 31 WHERE id = 3 RETURNING v", "31"); is(d, "INSERT INTO a VALUES (3, 1) ON CONFLICT (id) DO UPDATE SET v = 32 RETURNING v", "32"); is(d, "{\"insert\":\"c\",\"documents\":[{\"_id\":2}]}", "{\"n\":1}"); is(d, "{\"find\":\"c\",\"filter\":{\"_id\":2}}", "[{\"_id\":2}]"); is(d, "{\"update\":\"c\",\"updates\":[{\"q\":{\"_id\":2},\"u\":{\"$set\":{\"x\":2}}}]}", "!no right to update 'c'"); is(d, "{\"delete\":\"c\",\"deletes\":[{\"q\":{\"_id\":2},\"limit\":1}]}", "!no right to delete 'c'");
    for (int z = 0; z < 4; z++) { char q[100]; snprintf(q, sizeof q, "{\"insert\":\"cap\",\"documents\":[{\"_id\":%d}]}", z); is(d, q, "{\"n\":1}"); }      /* a capped collection takes out the oldest for whoever writes */
    as(d, "key:EF:01"); is(d, "DELETE FROM a WHERE id = 3 RETURNING id", "3"); is(d, "INSERT INTO a VALUES (4, 1)", "!no right to insert");
    as(d, NULL); is(d, "SELECT count(*) FROM b", "2"); is(d, "{\"count\":\"cap\"}", "{\"n\":2}"); is(d, "DROP ROLE clerk", "+0"); is(d, "SHOW USERS", "ann|account 1000, key AB:CD, password|;ben|key EF:01, password|boss;chief|key FF, password|"); is(d, "CREATE ROLE clerk", "+0"); as(d, "key:EF:01"); is(d, "SELECT v FROM a", "!no right");      /* a new role of an old name has nothing and nobody */
    /* a transaction of somebody, a table that is made anew */
    as(d, NULL); is(d, "GRANT all ON DATABASE main TO ben", "+0"); as(d, "key:EF:01"); is(d, "BEGIN", "+0"); is(d, "CREATE TABLE n (x int)", "+0"); is(d, "INSERT INTO n VALUES (1)", "+1"); is(d, "SELECT * FROM n", "1"); is(d, "COMMIT", "+0"); is(d, "GRANT select ON n TO ann", "!no right to grant"); is(d, "CREATE FUNCTION z() RETURNS int BEGIN RETURN 1; END", "!no right to grant");
    as(d, NULL); is(d, "GRANT select ON n TO ann", "+0"); as(d, "key:AB:CD"); is(d, "SELECT * FROM n", "1"); as(d, NULL); is(d, "ALTER TABLE n RENAME TO m", "+0"); as(d, "key:AB:CD"); is(d, "SELECT * FROM m", "1"); as(d, NULL); is(d, "DROP TABLE m", "+0"); is(d, "CREATE TABLE m (x int)", "+0"); is(d, "CREATE TABLE \"Big\" (x int)", "+0"); is(d, "GRANT select ON big TO ann", "+0"); as(d, "key:AB:CD"); is(d, "SELECT count(*) FROM big", "0"); is(d, "SELECT count(*) FROM \"Big\"", "0"); as(d, "key:AB:CD"); is(d, "SELECT * FROM m", "!no right");
    as(d, NULL); is(d, "GRANT select, grant ON b TO ann", "+0"); as(d, "key:AB:CD"); is(d, "GRANT select ON b TO ben", "+0"); is(d, "GRANT delete ON b TO ben", "!who does not have the right to delete"); is(d, "REVOKE select ON b FROM ben", "+0");
    /* accounts, passwords */
    as(d, NULL); is(d, "SET RIGHTS accounts", "+0"); as(d, "account:1000"); is(d, "SELECT current_user", "ann"); is(d, "SELECT count(*) FROM b", "2"); is(d, "DELETE FROM b", "!no right to delete"); as(d, "account:1001"); is(d, "SELECT v FROM b", "!no user of this file"); as(d, "key:EF:01"); is(d, "SELECT count(*) FROM a", "2");
    as(d, "key:FF"); is(d, "REVOKE grant ON * FROM chief", "+0"); is(d, "SET RIGHTS passwords", "!no right to grant"); as(d, NULL); is(d, "GRANT grant ON * TO chief", "+0"); as(d, "key:FF"); is(d, "SET RIGHTS passwords", "!not switch it off again");
    is(d, "SET RIGHTS passwords AS chief PASSWORD 'the wrong one'", "!wrong name or password"); is(d, "SET RIGHTS passwords AS nobody PASSWORD 'the chief here'", "!wrong name or password"); is(d, "SET RIGHTS passwords AS ann PASSWORD 'correct horse'", "!'ann' could not switch it off"); is(d, "SET RIGHTS accounts AS chief PASSWORD 'the chief here'", "!"); is(d, "SET RIGHTS passwords AS chief", "!password"); is(d, "SHOW RIGHTS", "accounts|chief");
    is(d, "SET RIGHTS passwords AS CHIEF PASSWORD 'the chief here'", "+0"); is(d, "SHOW RIGHTS", "passwords|chief"); is(d, "SELECT count(*) FROM b", "2"); is(d, "LOGOUT", "+0"); is(d, "SELECT count(*) FROM b", "!LOGIN says who"); is(d, "LOGIN chief PASSWORD 'the chief here'", "+0"); is(d, "SET RIGHTS accounts", "+0"); as(d, NULL); is(d, "SET RIGHTS passwords", "+0");
    is(d, "SELECT count(*) FROM b", "2"); is(d, "LOGIN ann PASSWORD 'wrong horse'", "!wrong name or password"); is(d, "LOGIN nobody PASSWORD 'wrong horse'", "!wrong name or password"); is(d, "LOGIN ann PASSWORD 'correct horse'", "+0"); is(d, "SHOW RIGHTS", "passwords|ann"); is(d, "DELETE FROM b", "!no right to delete"); is(d, "LOGOUT", "+0");
    as(d, "key:AB:CD"); is(d, "SELECT count(*) FROM b", "!LOGIN says who"); is(d, "LOGIN ann PASSWORD 'correct horse'", "+0"); is(d, "SELECT count(*) FROM b", "2"); as(d, NULL); is(d, "ALTER USER ann PASSWORD 'another horse'", "+0"); is(d, "LOGIN ann PASSWORD 'correct horse'", "!wrong"); want("login", vdb_login(d, "ann", "another horse", err, sizeof err), err, ""); is(d, "DROP USER ann", "!no right to grant"); want("logout", vdb_login(d, NULL, NULL, err, sizeof err), err, "");
    /* keys */
    is(d, "CREATE DATABASE db0", "+0"); want("keys", vdb_key_open(d, NULL, &k, err, sizeof err), err, ""); c = vdb_key_connect(k); keyed(c, "SET k 1", "+OK"); keyed(c, "GET k", "1"); as(d, "key:AB:CD"); keyed(c, "GET k", "-NOPERM"); keyed(c, "PING", "+PONG"); keyed(c, "AUTH ann nothing", "-WRONGPASS"); keyed(c, "AUTH ann another", "-WRONGPASS"); vdb_key_leave(c); vdb_key_abandon(k);
    as(d, NULL); is(d, "CREATE USER kim PASSWORD 'keys-only'", "+0"); is(d, "GRANT select ON db0.keys TO kim", "+0"); want("keys", vdb_key_open(d, NULL, &k, err, sizeof err), err, ""); c = vdb_key_connect(k); as(d, "key:77"); keyed(c, "HELLO 2 AUTH kim nope", "-WRONGPASS"); keyed(c, "AUTH kim keys-only", "+OK"); keyed(c, "GET k", "1"); keyed(c, "SET k 2", "-NOPERM"); keyed(c, "FLUSHALL", "-NOPERM"); keyed(c, "COPY k z DB 1", "-NOPERM"); keyed(c, "SELECT 1", "+OK"); keyed(c, "GET k", "-NOPERM"); keyed(c, "SELECT 0", "+OK");
    keyed(c, "MULTI", "+OK"); keyed(c, "GET k", "+QUEUED"); keyed(c, "SELECT 1", "+QUEUED"); keyed(c, "GET k", "+QUEUED"); keyed(c, "EXEC", "-NOPERM"); keyed(c, "SELECT 0", "+OK"); keyed(c, "MULTI", "+OK"); keyed(c, "DEL k", "-NOPERM"); keyed(c, "EXEC", "-EXECABORT"); keyed(c, "GET k", "1");
    as(d, NULL); is(d, "GRANT all ON DATABASE db0 TO kim", "+0"); as(d, "key:77"); keyed(c, "SET k 3", "+OK"); keyed(c, "GET k", "3"); keyed(c, "SELECT 1", "+OK"); keyed(c, "SET k 3", "-NOPERM"); keyed(c, "RESET", "+RESET"); keyed(c, "GET k", "-NOPERM"); vdb_key_leave(c); want("close", vdb_key_close(k, err, sizeof err), err, ""); vdb_use(d, "main", err, sizeof err);
    /* the file as it is, a copy, and one opened anew */
    want("whole", vdb_whole_file(p, "key:FF", err, sizeof err), err, "!no right"); as(d, NULL); is(d, "SET RIGHTS network", "+0"); want("whole", vdb_whole_file(p, "key:FF", err, sizeof err), err, ""); want("whole", vdb_whole_file(p, "key:AB:CD", err, sizeof err), err, "!no right"); want("whole", vdb_whole_file(p, NULL, err, sizeof err), err, "!no user of this file");
    want("backup", vdb_backup(p, two, err, sizeof err), err, ""); e = again(NULL, two, o); as(e, "key:EF:01"); is(e, "SELECT count(*) FROM b", "2"); is(e, "SELECT * FROM db0.keys", "!no right"); vdb_close(e, err, sizeof err);
    is(d, "DROP USER ann", "+0"); is(d, "DROP USER ann", "!no user 'ann'"); is(d, "DROP USER IF EXISTS ann", "+0"); is(d, "CREATE USER ann KEY 'AB:CD'", "+0"); as(d, "key:AB:CD"); is(d, "SELECT * FROM a", "!no right"); as(d, NULL); is(d, "SET RIGHTS off", "+0"); as(d, "key:99"); is(d, "SELECT count(*) FROM a", "2"); as(d, NULL);
    return d;
}
/* a table with triggers and computed columns goes back to a version: the triggers do not run, and every rule still holds */
static Vdb *back(Vdb *d, const char *p, const VdbOpt *o) {
    is(d, "CREATE TABLE log (n int)", "+0"); is(d, "CREATE TABLE up (id int PRIMARY KEY)", "+0"); is(d, "INSERT INTO up VALUES (1), (2)", "+2");
    is(d, "CREATE TABLE t (id int PRIMARY KEY, a int, u int REFERENCES up (id), b int GENERATED ALWAYS AS (a * 2) STORED, x text, y text GENERATED ALWAYS AS (upper(x)) STORED)", "+0");
    is(d, "INSERT INTO t (id, a, u, x) VALUES (1, 1, 1, 'q'), (2, 2, 2, NULL), (3, NULL, NULL, '')", "+3");
    is(d, "CREATE TRIGGER tb BEFORE INSERT OR UPDATE ON t BEGIN SET NEW.a = NEW.a + 100; END", "+0"); is(d, "CREATE TRIGGER ta AFTER INSERT OR UPDATE OR DELETE ON t BEGIN INSERT INTO log VALUES (1); END", "+0");
    is(d, "UPDATE t SET a = 5, x = 'zz' WHERE id = 1 KEEP VERSION", "+1"); is(d, "DELETE FROM t WHERE id = 2 KEEP VERSION", "+1"); is(d, "INSERT INTO t (id, a, x) VALUES (4, 4, 'n') KEEP VERSION", "+1");
    is(d, "SELECT id, a, b, y FROM t ORDER BY id", "1|105|210|ZZ;3|~|~|;4|104|208|N"); is(d, "SELECT count(*) FROM log", "3");
    is(d, "RESTORE TABLE t TO VERSION 1 KEEP VERSION", "+0"); is(d, "SELECT * FROM t ORDER BY id", "1|1|1|2|q|Q;2|2|2|4|~|~;3|~|~|~||"); is(d, "SELECT count(*) FROM log", "3");
    is(d, "RESTORE TABLE t TO VERSION 4 KEEP VERSION", "+0"); is(d, "SELECT id, a, b, y FROM t ORDER BY id", "1|105|210|ZZ;3|~|~|;4|104|208|N"); is(d, "SELECT count(*) FROM log", "3");
    is(d, "UPDATE t SET a = 6 WHERE id = 4", "+1"); is(d, "SELECT a, b FROM t WHERE id = 4", "106|212"); is(d, "SELECT count(*) FROM log", "4");      /* they run again */
    is(d, "CREATE PROCEDURE r() BEGIN RESTORE TABLE t TO VERSION 1; END", "!");
    is(d, "CREATE SCOPE one ON t (a)", "+0"); is(d, "RESTORE TABLE t TO VERSION 1 SCOPE one", "!would not be what its rule says"); is(d, "CREATE SCOPE two ON t (a, b)", "+0"); is(d, "RESTORE TABLE t TO VERSION 1 SCOPE two KEEP VERSION", "+0"); is(d, "SELECT id, a, b, y FROM t ORDER BY id", "1|1|2|ZZ;3|~|~|;4|106|212|N"); is(d, "UPDATE t SET a = 5 WHERE id = 1", "+1");
    /* what the version refers to is gone; the rule says something else by now */
    is(d, "DELETE FROM up WHERE id = 2", "+1"); is(d, "RESTORE TABLE t TO VERSION 1", "!"); is(d, "SELECT count(*) FROM t", "3"); is(d, "INSERT INTO up VALUES (2)", "+1");
    is(d, "ALTER TABLE t DROP COLUMN b", "+0"); is(d, "ALTER TABLE t ADD COLUMN b int GENERATED ALWAYS AS (a * 3) STORED", "+0"); is(d, "RESTORE TABLE t TO VERSION 1", "!part of the rules"); is(d, "SELECT id, a, b FROM t ORDER BY id", "1|105|315;3|~|~;4|106|318");
    /* where the programs are not approved it does not go either, and not around the commands */
    char err[600] = "", *a = vdb_address(p, "main", "t"); W5Write w; w5_write_defaults(&w); want("w5_restore", w5_restore(a, 1, NULL, &w, err, sizeof err), err, "!has triggers"); free(a);
    conf("sql_conf2"); d = again(d, p, o); is(d, "RESTORE TABLE t TO VERSION 1", "!not approved"); conf("sql_conf"); return again(d, p, o);
}
int main(int argc, char **argv) {
    const char *file = NULL; for (int k = 1; k < argc; k++) if (!strcmp(argv[k], "-v")) loud = 1; else if (!strcmp(argv[k], "-f") && k + 1 < argc) file = argv[++k]; else dir = argv[k];
    {   static char full[4096];                                      /* a relative folder of settings is not taken: approvals would go into those of this account */
#ifdef _WIN32
        if (!_fullpath(full, dir, sizeof full) || strlen(full) > 700) { printf("no such folder, or its path is too long\n"); return 2; }
#else
        char *abs = realpath(dir, NULL); if (!abs || strlen(abs) > 700) { printf("no such folder, or its path is too long\n"); free(abs); return 2; }
        strcpy(full, abs); free(abs);
#endif
        dir = full; }
    dump_gone(dir); gone("sql_conf");
    { char c[900]; snprintf(c, sizeof c, "%s/sql_conf", dir);         /* what these checks approve is no business of this account */
#ifdef _WIN32
      _putenv_s("VCOL_CONFIG_DIR", c); }
#else
      setenv("VCOL_CONFIG_DIR", c, 1); }
#endif
    char p[900], err[600]; snprintf(p, sizeof p, "%s/sql_test.vcol", dir); files_gone(); (gone("sql_test."), gone("Config.vcol")); Vdb *d = NULL; VdbOpt o; memset(&o, 0, sizeof o); o.create = 1;
    if (vdb_open(p, &o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err)) { printf("cannot open: %s\n", err); return 1; }
    if (file) { char line[20000]; FILE *f = fopen(file, "r"); while (f && fgets(line, sizeof line, f)) { line[strcspn(line, "\n")] = 0; if (!*line) continue; char *a = answer(d, line); printf("%s\n    %s\n", line, a); free(a); } if (f) fclose(f); keys_open(1); vdb_close(d, err, sizeof err); (gone("sql_test."), gone("Config.vcol")); return 0; }
    for (size_t k = 0; k < sizeof all / sizeof *all; k++) {
        if (strcmp(all[k][0], "@new")) { is(d, all[k][0], all[k][1]); continue; }
        keys_open(1); vdb_close(d, err, sizeof err); files_gone(); (gone("sql_test."), gone("Config.vcol")); d = NULL;             /* the next ones begin with an empty file */
        if (vdb_open(p, &o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err)) { printf("cannot open: %s\n", err); return 1; }
    }
    keys_open(1); vdb_close(d, err, sizeof err); files_gone(); (gone("sql_test."), gone("Config.vcol")); d = NULL;
    if (vdb_open(p, &o, &d, err, sizeof err) || vdb_use(d, "main", err, sizeof err)) { printf("cannot open: %s\n", err); return 1; }
    d = streams(d, p, &o); vdb_close(d, err, sizeof err); (gone("sql_test."), gone("Config.vcol")); d = again(NULL, p, &o);
    d = programs(d, p, &o); vdb_close(d, err, sizeof err); (gone("sql_test."), gone("Config.vcol")); d = again(NULL, p, &o);
    d = rights(d, p, &o); vdb_close(d, err, sizeof err); (gone("sql_test."), gone("Config.vcol")); d = again(NULL, p, &o);
    d = back(d, p, &o); vdb_close(d, err, sizeof err); (gone("sql_test."), gone("Config.vcol")); gone("sql_conf/"); gone("sql_conf2/");
    printf("commands: %d of %d as expected\n", done - bad, done);
    files_gone(); dump_gone(dir);
    return bad != 0;
}
