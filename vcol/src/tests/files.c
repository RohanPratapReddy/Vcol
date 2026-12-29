/* Trees and graphs from the files of other programs and back into them (utils/graphs/files.c): files written by hand, random columns through a format and back, texts with damage. What a
 * parser accepts is written, and must be whole for both checkers.
 *   files [HOW_MANY [SEED]] */
#define CHANGES_NO_MAIN
#include "changes.c"
#include <zlib.h>
#include <zstd.h>

static const char *const F[] = {"none", "graphml", "node-link", "mtx", "nested", "newick", "nexus", "dot", "edges", "nodes", "parents"};
/* a text -> the file at path. 0, or -1 with er */
static int bring(int format, const char *text, uint64_t n, const W5FileOpt *o, char **notes) {
    W5In in[2]; W5Keep k = {0}; uint32_t m = 0; W5Write w = how();
    const char *seeds = getenv("FILES_SEEDS");                          /* a folder: the texts become first inputs of the fuzz target FUZZ_FILES */
    if (seeds && n < 5000) {
        static int number; char to[600];
        snprintf(to, sizeof to, "%s/files_%d", seeds, number++);
        FILE *f = fopen(to, "wb");
        if (f) { fputc('0' + format - 1, f); fwrite(text, 1, n, f); fclose(f); }
    }
    remove(path);
    int bad = w5_graph_parse(format, (const uint8_t *)text, n, o, in, &m, &k, notes, er, sizeof er);
    if (!bad) bad = w5_write(path, in, m, &w, er, sizeof er);
    w5b_keep_free(&k);
    return bad;
}
/* column c of the file at path as text, a line for each row */
static char *shown(uint32_t c) {
    W5Many *s = w5set_open(path, 2, er, sizeof er);
    W5Val v; char *o = NULL;
    if (!s) return NULL;
    if (c < w5set_ncols(s) && !w5set_values(s, c, 0, w5set_rows(s), &v, er, sizeof er)) {
        const uint64_t n = v.rows ? v.ends[v.rows - 1] : 0;
        o = malloc(n + v.rows + 1); char *p = o;
        for (uint64_t r = 0, a = 0; r < v.rows; a = v.ends[r++]) { memcpy(p, v.bytes + a, v.ends[r] - a); p += v.ends[r] - a; *p++ = '\n'; }
        *(p > o ? p - 1 : p) = 0;
        w5v_free(&v);
    }
    w5set_close(s);
    return o;
}
static char *give(int format, uint64_t row, uint64_t count, const W5FileOpt *o, char **notes) {        /* count 0: all rows */
    W5Many *s = w5set_open(path, 2, er, sizeof er);
    uint8_t *t = NULL; uint64_t n = 0;
    if (!s) return NULL;
    if (notes) *notes = NULL;
    if (w5_graph_print(format, s, 0, row, count ? count : w5set_rows(s) - row, o, &t, &n, notes, er, sizeof er)) t = NULL; else { t = realloc(t, n + 1); t[n] = 0; }
    w5set_close(s);
    return (char *)t;
}
/* want: what Vcol shows; about: the same for the column beside it; back: the text that is written, "" the same as given; notes: a word in them. NULL: not looked at */
typedef struct { int format; const char *text, *want, *about, *back, *notes; W5FileOpt o; int to; } Case;
static void good(const Case *c) {
    char *notes = NULL, *t;
    er[0] = 0;
    if (bring(c->format, c->text, strlen(c->text), &c->o, &notes)) { CHECK(0, "%s: %s\n%s", F[c->format], er, c->text); free(notes); return; }
    CHECK(both(c->text, NULL) == 1, "%s", c->text);
    t = shown(0); CHECK(t && (!c->want || !strcmp(t, c->want)), "%s\n  gave %s\n  not  %s", c->text, t ? t : er, c->want ? c->want : ""); free(t);
    if (c->about) { t = shown(1); CHECK(t && !strcmp(t, c->about), "%s\n  beside it %s", c->text, t ? t : "nothing"); free(t); }
    CHECK(c->notes ? notes && strstr(notes, c->notes) : !notes, "%s\n  notes: %s", c->text, notes ? notes : "none");
    free(notes);
    if (c->back) {
        const char *want = *c->back ? c->back : c->text;
        t = give(c->to ? c->to : c->format, 0, 0, &c->o, &notes);
        CHECK(t && !strcmp(t, want), "%s\n  is written as\n%s", want, t ? t : er);
        free(t); free(notes);
    }
}
static void no(int format, const char *text, const char *why) {
    char *notes = NULL;
    er[0] = 0;
    const int bad = bring(format, text, strlen(text), NULL, &notes);
    CHECK(bad && strstr(er, why), "%s: %s\n  %s", F[format], text, bad ? er : "accepted");
    free(notes);
}
#define GM "<graphml xmlns=\"http://graphml.graphdrawing.org/xmlns\">"
#define GM_ "</graphml>"
static void by_hand(void) {
    static const Case all[] = {
        /* the example of the primer: types, defaults, an edge with a direction of its own */
        {W5FILE_GRAPHML, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- one -->" GM "<key id=\"d0\" for=\"node\" attr.name=\"color\" attr.type=\"string\"><default>yellow</default></key><key id=\"d1\" for=\"edge\" attr.name=\"weight\" attr.type=\"double\"/>"
            "<graph id=\"G\" edgedefault=\"undirected\"><node id=\"n0\"><data key=\"d0\">gr&lt;&#x65;&#233;n</data></node><node id=\"n1\"/><edge id=\"e0\" source=\"n0\" target=\"n1\"><data key=\"d1\"> 1 </data></edge><edge source=\"n1\" target=\"n0\" directed=\"true\"/></graph>" GM_,
            "{\"nodes\":[{\"id\":\"n0\",\"color\":\"gr<e\303\251n\"},{\"id\":\"n1\",\"color\":\"yellow\"}],\"edges\":[{\"source\":\"n0\",\"target\":\"n1\",\"id\":\"e0\",\"directed\":false,\"weight\":1.0},{\"source\":\"n1\",\"target\":\"n0\",\"id\":null,\"directed\":true,\"weight\":null}],\"directed\":\"mixed\"}", "{\"id\":\"G\"}"},
        {W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><node id=\"a\"/><node id=\"b\"/><node id=\"c\"/><hyperedge><endpoint node=\"a\" type=\"in\"/><endpoint node=\"b\"/><endpoint node=\"c\" type=\"out\" port=\"p\"/></hyperedge><edge source=\"a\" target=\"b\"/></graph>" GM_,
            "{\"nodes\":[{\"id\":\"a\"},{\"id\":\"b\"},{\"id\":\"c\"}],\"edges\":[{\"members\":[{\"node\":\"a\",\"side\":\"source\",\"port\":null},{\"node\":\"b\",\"port\":null},{\"node\":\"c\",\"side\":\"target\",\"port\":\"p\"}]},{\"members\":[{\"node\":\"a\",\"side\":\"source\",\"port\":null},{\"node\":\"b\",\"side\":\"target\",\"port\":null}]}],\"directed\":true,\"hyper\":true}"},
        {W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><node id=\"a\"><port name=\"N\"><port name=\"x\"/></port><port name=\"S\"/><graph id=\"in\" edgedefault=\"directed\"><node id=\"b\"/></graph></node><edge source=\"a\" target=\"b\" sourceport=\"N\"/></graph>" GM_,
            "{\"nodes\":[{\"id\":\"a\",\"ports\":[{\"name\":\"N\",\"ports\":[{\"name\":\"x\"}]},{\"name\":\"S\"}],\"graph\":\"in\",\"inside\":null},{\"id\":\"b\",\"ports\":null,\"graph\":null,\"inside\":\"a\"}],\"edges\":[{\"source\":\"a\",\"target\":\"b\",\"sourceport\":\"N\"}],\"directed\":true}", NULL, NULL, "inside"},
        {W5FILE_NODELINK, "{\"directed\": true, \"multigraph\": false, \"graph\": {\"name\": \"x\"}, \"nodes\": [{\"kind\": \"k\", \"size\": 1.5, \"id\": \"a\"}, {\"kind\": \"l\", \"size\": NaN, \"id\": \"b\"}], \"edges\": [{\"w\": 2, \"source\": \"a\", \"target\": \"b\"}]}\n",
            "{\"nodes\":[{\"kind\":\"k\",\"id\":\"a\",\"size\":1.5},{\"kind\":\"l\",\"id\":\"b\",\"size\":NaN}],\"edges\":[{\"source\":\"a\",\"target\":\"b\",\"w\":2}],\"directed\":true}", "{\"multigraph\":false,\"name\":\"x\"}", ""},
        {W5FILE_NODELINK, "{\"directed\":false,\"nodes\":[{\"id\":1},{\"id\":2}],\"links\":[{\"source\":2,\"target\":1}]}", "{\"nodes\":[{\"id\":1},{\"id\":2}],\"edges\":[{\"source\":1,\"target\":2}],\"directed\":false}"},
        {W5FILE_NODELINK, "{\"nodes\":[{\"id\":1}],\"links\":[]}", "{\"nodes\":[{\"id\":1}],\"edges\":[],\"directed\":false}", .notes = "undirected"},
        {W5FILE_MTX, "%%MatrixMarket matrix coordinate real general\n% a\n%b\n3 3 2\n1 2 0.5\n3 1 -2e10\n", "{\"nodes\":[{},{},{}],\"edges\":[{\"source\":0,\"target\":1,\"weight\":0.5},{\"source\":2,\"target\":0,\"weight\":-20000000000.0}],\"directed\":true}", "{\"comment\":\" a\\nb\"}",
            "%%MatrixMarket matrix coordinate real general\n% a\n%b\n3 3 2\n1 2 0.5\n3 1 -20000000000.0\n"},
        {W5FILE_MTX, "%%MatrixMarket matrix coordinate integer skew-symmetric\n3 3 1\n3 1 7\n", "{\"nodes\":[{},{},{}],\"edges\":[{\"source\":0,\"target\":2,\"weight\":7}],\"directed\":false}", "{\"symmetry\":\"skew-symmetric\"}", ""},
        {W5FILE_MTX, "%%MatrixMarket matrix coordinate pattern general\n1 2 1\n1 2\n", "{\"nodes\":[{\"kind\":\"row\"},{\"kind\":\"column\"},{\"kind\":\"column\"}],\"edges\":[{\"source\":0,\"target\":2}],\"directed\":true}", NULL, ""},
        {W5FILE_MTX, "%%MatrixMarket matrix coordinate complex hermitian\n2 2 1\n2 1 1.0 -2.5\n", NULL, "{\"symmetry\":\"hermitian\"}", ""},
        {W5FILE_NESTED, "{\"name\": \"a\", \"children\": [{\"name\": \"b\", \"children\": [{\"name\": \"c\"}]}, {\"name\": \"d\"}]}\n", "{\"name\":\"a\",\"children\":[{\"name\":\"b\",\"children\":[{\"name\":\"c\"}]},{\"name\":\"d\"}]}", NULL, ""},
        {W5FILE_NESTED, "{\"items\": [{}, {\"items\": [{}]}]}\n", "{\"children\":[{},{\"children\":[{}]}]}", NULL, "", .o = {.children = "items"}},
        {W5FILE_NESTED, "[{\"v\": 1}, {\"v\": null, \"children\": [{\"v\": 3}]}]\n[]\n", "[{\"v\":1},{\"v\":null,\"children\":[{\"v\":3}]}]\n[]", NULL, ""},
        {W5FILE_NEWICK, "((raccoon:19.19959,bear:6.80041)[&x]:0.846,'a ''b_'[c],d_e)root;\n", "{\"name\":\"root\",\"length\":null,\"comment\":null,\"children\":[{\"name\":null,\"length\":0.846,\"comment\":\"&x\",\"children\":[{\"name\":\"raccoon\",\"length\":19.19959,\"comment\":null},{\"name\":\"bear\",\"length\":6.80041,\"comment\":null}]},{\"name\":\"a 'b_\",\"length\":null,\"comment\":\"c\"},{\"name\":\"d e\",\"length\":null,\"comment\":null}]}", NULL,
            "((raccoon:19.19959,bear:6.80041):0.846[&x],'a ''b_'[c],'d e')root;\n"},
        {W5FILE_NEWICK, "[&R] (,(,));\n[&U] A;\n", "{\"name\":null,\"length\":null,\"children\":[{\"name\":null,\"length\":null},{\"name\":null,\"length\":null,\"children\":[{\"name\":null,\"length\":null},{\"name\":null,\"length\":null}]}]}\n{\"name\":\"A\",\"length\":null}", "{\"rooted\":true}\n{\"rooted\":false}", ""},
        {W5FILE_NEXUS, "#NEXUS\n[x]Begin Trees;\n Translate 1 Homo_sapiens, 2 'P. t', ;\n tree * one = [&R] (1:1,2:2);\n utree two=(2,x);\nEnd;\n", "{\"name\":null,\"length\":null,\"children\":[{\"name\":\"Homo sapiens\",\"length\":1.0},{\"name\":\"P. t\",\"length\":2.0}]}\n{\"name\":null,\"length\":null,\"children\":[{\"name\":\"P. t\",\"length\":null},{\"name\":\"x\",\"length\":null}]}", NULL,
            "#NEXUS\nbegin trees;\n  tree * one = [&R] ('Homo sapiens':1.0,'P. t':2.0);\n  tree two = [&U] ('P. t',x);\nend;\n"},
        {W5FILE_NEXUS, "#NEXUS\nbegin data; matrix a 'b;c' [;]; end;\nbegin trees; tree t = (a,b); end;", NULL, "{\"name\":\"t\"}", NULL, "data"},
        /* written as something else */
        {W5FILE_NODELINK, "{\"directed\":false,\"nodes\":[{\"id\":\"a \\\"q\\\"\",\"c\":1},{\"id\":\"b\",\"c\":null}],\"links\":[{\"source\":\"a \\\"q\\\"\",\"target\":\"b\",\"w\":0.5}]}", NULL, NULL, "graph {\n  \"a \\\"q\\\"\" [\"c\"=\"1\"];\n  \"b\";\n  \"a \\\"q\\\"\" -- \"b\" [\"w\"=\"0.5\"];\n}\n", .to = W5FILE_DOT},
        {W5FILE_NODELINK, "{\"directed\":true,\"nodes\":[{\"id\":\"a,b\"},{\"id\":\"b\"}],\"links\":[{\"source\":\"a,b\",\"target\":\"b\",\"w\":0.5,\"t\":\"\"},{\"source\":\"b\",\"target\":\"b\",\"w\":null,\"t\":null}]}", NULL, NULL, "source,target,w,t\n\"a,b\",b,0.5,\"\"\nb,b,,\n", .to = W5FILE_EDGES},
        {W5FILE_NODELINK, "{\"directed\":true,\"nodes\":[{\"id\":7,\"kind\":\"k\",\"x\":true}],\"links\":[]}", NULL, NULL, "id,kind,x\n7,k,true\n", .to = W5FILE_NODES},
        {W5FILE_NESTED, "{\"id\":\"r\",\"v\":1,\"children\":[{\"id\":\"s\",\"v\":2}]}", NULL, NULL, "id,parent,v\nr,,1\ns,r,2\n", .to = W5FILE_PARENTS},
        {W5FILE_NESTED, "{\"v\":1,\"children\":[{\"v\":2}]}", NULL, NULL, "digraph {\n  0 [\"v\"=\"1\"];\n  1 [\"v\"=\"2\"];\n  0 -> 1;\n}\n", .to = W5FILE_DOT}};
    for (size_t k = 0; k < sizeof all / sizeof *all; k++) good(&all[k]);
    /* Latin-1, and a piece of XML of another program */
    good(&(Case){W5FILE_GRAPHML, "<?xml version='1.0' encoding='ISO-8859-1'?>" GM "<graph edgedefault='directed'><node id='\351'/></graph>" GM_, "{\"nodes\":[{\"id\":\"\303\251\"}],\"edges\":[],\"directed\":true}"});
    good(&(Case){W5FILE_GRAPHML, "<graphml xmlns:y=\"http://y\"><key id=\"k\" for=\"node\" yfiles.type=\"nodegraphics\"/><graph edgedefault=\"directed\"><node id=\"a\"><data key=\"k\"><y:S a=\"1\">t</y:S></data></node></graph></graphml>",
        "{\"nodes\":[{\"id\":\"a\",\"k\":null,\"xml:k\":\"<y:S a=\\\"1\\\">t</y:S>\"}],\"edges\":[],\"directed\":true}", "{\"xml:ns\":{\"y\":\"http://y\"}}"});
    /* nothing is fetched, defined or guessed */
    no(W5FILE_GRAPHML, "<!DOCTYPE graphml [<!ENTITY a \"aaaa\"><!ENTITY b \"&a;&a;\">]>" GM "<graph edgedefault=\"directed\"><node id=\"&b;\"/></graph>" GM_, "document type");
    no(W5FILE_GRAPHML, "<!DOCTYPE graphml [<!ENTITY x SYSTEM \"file:///etc/passwd\">]>" GM GM_, "document type");
    no(W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><node id=\"&x;\"/></graph>" GM_, "an entity");
    no(W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><locator href=\"http://x\"/></graph>" GM_, "not known here");
    no(W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><node id=\"a\"/><edge source=\"a\" target=\"b\"/></graph>" GM_, "is not the id of a node");
    no(W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><node id=\"a\"/><node id=\"a\"/><edge source=\"a\" target=\"a\"/></graph>" GM_, "id");
    no(W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><node id=\"a\"></graph>" GM_, "another element");
    no(W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><node id=\"a\" id=\"b\"/></graph>" GM_, "twice");
    no(W5FILE_GRAPHML, GM "<graph edgedefault=\"directed\"><node id=\"&#0;\"/></graph>" GM_, "no character");
    no(W5FILE_GRAPHML, GM "<key id=\"k\" for=\"node\" attr.name=\"n\" attr.type=\"int\"/><graph edgedefault=\"directed\"><node id=\"a\"><data key=\"k\">x</data></node></graph>" GM_, "not of the type");
    no(W5FILE_GRAPHML, GM, "inside an element"); no(W5FILE_GRAPHML, GM GM_, "no graph"); no(W5FILE_GRAPHML, "", "no element"); no(W5FILE_GRAPHML, "<a/>", "no GraphML");
    no(W5FILE_GRAPHML, "<?xml version=\"1.0\" encoding=\"utf-16\"?><a/>", "coding");
    no(W5FILE_NODELINK, "{\"nodes\":[]}", "it has no"); no(W5FILE_NODELINK, "[3]", "an object"); no(W5FILE_NODELINK, "", "");
    no(W5FILE_MTX, "%%MatrixMarket matrix array real general\n2 2\n1\n", "matrix column");
    no(W5FILE_MTX, "%%MatrixMarket matrix coordinate real general\n99999999999999 99999999999999 1\n1 1 1\n", "limit");
    no(W5FILE_MTX, "%%MatrixMarket matrix coordinate real general\n2 2 9999999999\n1 1 1\n", "promised");
    no(W5FILE_MTX, "%%MatrixMarket matrix coordinate real general\n2 2 1\n0 1 1\n", "within the size");
    no(W5FILE_MTX, "%%MatrixMarket matrix coordinate real symmetric\n2 2 1\n1 2 1\n", "above the diagonal");
    no(W5FILE_NEWICK, "((a,b);", "without its )"); no(W5FILE_NEWICK, "(a,b)", "without its ;"); no(W5FILE_NEWICK, "(a,b));", "outside"); no(W5FILE_NEWICK, "(a b);", "two names"); no(W5FILE_NEWICK, "(a:x);", "no number"); no(W5FILE_NEWICK, "[a;", "without an end"); no(W5FILE_NEWICK, ";", "without a tree"); no(W5FILE_NEWICK, "", "no tree");
    no(W5FILE_NEXUS, "#NEXUS begin trees; tree a = (x,y);", "without its end"); no(W5FILE_NESTED, "[3]", "a tree is"); no(W5FILE_DOT, "digraph {}", "written, not read");
    /* strict: what would be a note is an error */
    { char *notes = NULL; const W5FileOpt o = {.strict = 1}; const char *t = "{\"nodes\":[],\"links\":[]}"; CHECK(bring(W5FILE_NODELINK, t, strlen(t), &o, &notes) && strstr(er, "does not say"), "strict: %s", er); free(notes); }
    CHECK(w5_file_format(NULL, "a/b.graphml.gz") == W5FILE_GRAPHML && w5_file_format(NULL, "x.nwk") == W5FILE_NEWICK && !w5_file_format(NULL, "x.csv") && w5_file_format("node-link", NULL) == W5FILE_NODELINK && !w5_file_format("x", NULL), "names of formats");
}
/* depth is no recursion */
static void deep(void) {
    const uint64_t n = 90000;
    char *t = malloc(n * 2 + 2);
    memset(t, '(', n); memset(t + n, ')', n); t[2 * n] = ';'; t[2 * n + 1] = 0;
    CHECK(!bring(W5FILE_NEWICK, t, 2 * n + 1, NULL, NULL), "deep: %s", er);
    char *b = give(W5FILE_NEWICK, 0, 0, NULL, NULL);
    CHECK(b && strlen(b) == 2 * n + 2 && !memcmp(b, t, 2 * n + 1), "deep: %s", er);
    free(b);
    memset(t, '[', 2 * n);
    CHECK(bring(W5FILE_NEWICK, t, 2 * n, NULL, NULL) && bring(W5FILE_NODELINK, t, 2 * n, NULL, NULL), "deep: accepted");
    free(t);
}
/* gzip around it; cut, it is refused */
static void packed(void) {
    const char *t = "(a:1.0,b:2.0)c;\n"; uint8_t z[200]; char *notes = NULL;
    z_stream s = {.next_in = (Bytef *)(uintptr_t)t, .avail_in = (uInt)strlen(t), .next_out = z, .avail_out = sizeof z};
    deflateInit2(&s, 9, Z_DEFLATED, 31, 8, 0); deflate(&s, Z_FINISH); const uint64_t n = sizeof z - s.avail_out; deflateEnd(&s);
    CHECK(!bring(W5FILE_NEWICK, (char *)z, n, NULL, &notes), "gzip: %s", er); free(notes);
    char *b = give(W5FILE_NEWICK, 0, 0, NULL, NULL); CHECK(b && !strcmp(b, t), "gzip: %s", b ? b : er); free(b);
    for (uint64_t k = 2; k < n; k++) { CHECK(bring(W5FILE_NEWICK, (char *)z, k, NULL, &notes), "gzip cut at %llu", (unsigned long long)k); free(notes); }
    const size_t m = ZSTD_compress(z, sizeof z, t, strlen(t), 3);
    CHECK(!bring(W5FILE_NEWICK, (char *)z, m, NULL, &notes), "zstd: %s", er); free(notes);
    CHECK(bring(W5FILE_NEWICK, (char *)z, m - 1, NULL, &notes), "zstd cut"); free(notes);
}
static void settings(void) { c_shape = (int)(rng() % 4); c_many = (int)(rng() % 2); c_bfs = (int)(rng() % 2); c_form = 1 + (int)(rng() % 4); c_way = (int)(rng() % 3); c_given = (int)(rng() % 4); c_plain = rng() % 4 == 0; }
/* a random column, each row and then all of them: out, in again, the same */
static void round_trip(uint64_t round) {
    settings();
    if (round % 3 == 0) c_given = W5G_MEMBERS;
    Part p; part_make(&p, 1 + rng() % 12);
    W5Write w = how();
    char *mine;
    char home[sizeof path]; memcpy(home, path, sizeof path);
    for (int c = 0; c < 2; c++) {
        remove(home); memcpy(path, home, sizeof path);
        if (w5_write(home, &p.in[c], 1, &w, er, sizeof er)) { CHECK(0, "round %llu: %s", (unsigned long long)round, er); continue; }
        static const int to[2][3] = {{W5FILE_NESTED, 0, 0}, {W5FILE_GRAPHML, W5FILE_NODELINK, 0}};
        for (int z = 0; to[c][z]; z++) for (uint64_t r = 0; r <= p.rows.n; r++) {
            const int all = r == p.rows.n;
            uint64_t len = 1; int nulls = 0;
            for (uint64_t q = all ? 0 : r; q < (all ? r : r + 1); q++) { if (!p.rows.r[q].text[c]) nulls = 1; else len += strlen(p.rows.r[q].text[c]) + 1; }
            if (nulls || (all && !p.rows.n)) continue;
            mine = malloc(len); *mine = 0; { char *e = mine; for (uint64_t q = all ? 0 : r; q < (all ? r : r + 1); q++) { const size_t l = strlen(p.rows.r[q].text[c]); if (e > mine) *e++ = '\n'; memcpy(e, p.rows.r[q].text[c], l + 1); e += l; } }
            memcpy(path, home, sizeof path);
            char *t = give(to[c][z], all ? 0 : r, all ? 0 : 1, NULL, NULL), *notes = NULL;
            CHECK(t != NULL, "round %llu, %s: %s\n  %s", (unsigned long long)round, F[to[c][z]], er, mine);
            if (t) {
                snprintf(path, sizeof path, "%.*s.b", (int)sizeof path - 4, home);
                const int bad = bring(to[c][z], t, strlen(t), NULL, &notes);
                CHECK(!bad, "round %llu, %s: %s\n%s", (unsigned long long)round, F[to[c][z]], er, t);
                if (!bad) { char *got = shown(0); CHECK(got && !strcmp(got, mine), "round %llu, %s, row %llu:\n  %s\n  %s\n%s", (unsigned long long)round, F[to[c][z]], (unsigned long long)r, mine, got ? got : er, t); free(got); CHECK(both("back", NULL) == 1, "round %llu", (unsigned long long)round); }
                remove(path); free(notes);
            }
            free(t); free(mine);
        }
    }
    memcpy(path, home, sizeof path);
    part_free_(&p);
}
/* two tables of columns */
static void tables(void) {
    static const int32_t s[] = {5, 5, 9}, d[] = {9, 7, 5}; static const double w[] = {1, 2.5, 3}; static const int64_t id[] = {5, 7, 9, 11}, up[] = {0, 5, 5, 9}; static const uint8_t ok[] = {0, 1, 1, 1};
    static const uint8_t names[] = "xyzz"; static const uint64_t ends[] = {1, 2, 3, 4};
#define NUM(nm, v, k, b, n) {.name = (const uint8_t *)nm, .name_len = (uint32_t)strlen(nm), .kind = W5I_NUMBERS, .nk = k, .nw = b, .values = v, .rows = n}
    W5In e[3] = {NUM("source", s, 'i', 4, 3), NUM("target", d, 'i', 4, 3), NUM("w", w, 'f', 8, 3)}, v[2] = {NUM("id", id, 'i', 8, 4), {.name = (const uint8_t *)"kind", .name_len = 4, .kind = W5I_TEXT, .bytes = names, .ends = ends, .rows = 4}}, t[3] = {NUM("id", id, 'i', 8, 4), NUM("parent", up, 'i', 8, 4), v[1]}, o;
    W5Keep k = {0}; W5Write h = how(); char *g;
    t[1].valid = ok;
#define PUT(x) do { remove(path); CHECK(!(x) && !w5_write(path, &o, 1, &h, er, sizeof er), "tables: %s", er); g = shown(0); } while (0)
    PUT(w5_graph_of_tables(e, 3, NULL, 0, NULL, &o, &k, er, sizeof er));
    CHECK(g && !strcmp(g, "{\"nodes\":[{\"id\":5},{\"id\":9},{\"id\":7}],\"edges\":[{\"source\":5,\"target\":9,\"w\":1.0},{\"source\":5,\"target\":7,\"w\":2.5},{\"source\":9,\"target\":5,\"w\":3.0}],\"directed\":true}"), "edges: %s", g); free(g);
    PUT(w5_graph_of_tables(e, 3, v, 2, NULL, &o, &k, er, sizeof er));
    CHECK(g && strstr(g, "{\"kind\":\"z\",\"id\":11}") && both("tables", NULL) == 1, "edges and nodes: %s", g); free(g);
    PUT(w5_tree_of_table(t, 3, NULL, &o, &k, er, sizeof er));
    CHECK(g && !strcmp(g, "{\"kind\":\"x\",\"id\":5,\"children\":[{\"kind\":\"y\",\"id\":7},{\"kind\":\"z\",\"id\":9,\"children\":[{\"kind\":\"z\",\"id\":11}]}]}"), "parents: %s", g); free(g);
    v[0].rows = v[1].rows = 2;
    CHECK(w5_graph_of_tables(e, 3, v, 2, NULL, &o, &k, er, sizeof er) && strstr(er, "not in the table of nodes"), "tables: %s", er);
    { static const int64_t two[] = {5, 5}; const void *was = v[0].values; v[0].values = two; CHECK(w5_graph_of_tables(e, 3, v, 2, NULL, &o, &k, er, sizeof er) && strstr(er, "nodes, row 1"), "a node twice in the table: %s", er); v[0].values = was; }
    { static const int64_t loop[] = {7, 5, 5, 9}; static const uint8_t all[] = {1, 1, 1, 1}; t[1].values = loop; t[1].valid = all; remove(path); CHECK(w5_tree_of_table(t, 3, NULL, &o, &k, er, sizeof er) || w5_write(path, &o, 1, &h, er, sizeof er), "a circle is accepted as a tree"); }
    w5b_keep_free(&k);
}
static void damaged_files(uint64_t many) {
    static const struct { int f; const char *t; } seed[] = {
        {W5FILE_GRAPHML, "<?xml version=\"1.0\"?><graphml xmlns:vcol=\"urn:vcol\" xmlns:y=\"u\"><key id=\"a\" for=\"node\" attr.name=\"kind\" attr.type=\"string\" vcol:as=\"kind\"/><key id=\"b\" for=\"all\" attr.name=\"n\" attr.type=\"int\"/><graph id=\"g\" edgedefault=\"directed\" vcol:ids=\"number\"><node id=\"1\"><data key=\"a\">k</data><port name=\"p\"/><data key=\"b\">3</data></node><node id=\"2\"><![CDATA[ ]]></node><edge source=\"1\" target=\"2\" directed=\"false\"><desc>x&amp;</desc></edge></graph></graphml>"},
        {W5FILE_GRAPHML, "<graphml><key id=\"b\" for=\"endpoint\" attr.name=\"n\" attr.type=\"double\"><default>1</default></key><graph edgedefault=\"undirected\"><node id=\"a\"><graph edgedefault=\"directed\"><node id=\"b\"/></graph></node><hyperedge id=\"h\"><endpoint node=\"a\" type=\"in\"/><endpoint node=\"b\"><data key=\"b\">2</data></endpoint></hyperedge><edge source=\"a\" target=\"b\"/></graph></graphml>"},
        {W5FILE_NODELINK, "{\"directed\":true,\"vcol\":{\"escaped\":true,\"numbered\":false},\"graph\":{\"a\":1},\"nodes\":[{\"id\":\"a\",\"$id\":1},{\"id\":\"e\",\"vcol:edge\":true,\"vcol:edge.w\":2}],\"edges\":[{\"source\":\"a\",\"target\":\"e\",\"vcol:side\":\"source\"},{\"source\":\"e\",\"target\":\"a\",\"vcol:side\":\"target\"}]}"},
        {W5FILE_NODELINK, "{\"directed\":true,\"nodes\":[{\"id\":0},{\"id\":1}],\"edges\":[{\"source\":0,\"target\":1,\"vcol:directed\":false},{\"source\":1,\"target\":0,\"vcol:directed\":false,\"vcol:twin\":true}]}"},
        {W5FILE_MTX, "%%MatrixMarket matrix coordinate real symmetric\n%c\n3 3 2\n2 1 0.5\n3 3 1e3\n"}, {W5FILE_NESTED, "{\"id\":1,\"a\":NaN,\"children\":[{\"id\":2,\"children\":[{}]},{\"kind\":\"x\"}]}"},
        {W5FILE_NEWICK, "[&R](a:1,(b_c,'d''e'[x]:2)f)g:0;(,);"}, {W5FILE_NEXUS, "#NEXUS begin trees;translate 1 a,2 b;tree*t=[&U](1,2);end;begin x;y;end;"}};
    uint64_t taken = 0;
    for (uint64_t q = 0; q < many; q++) {
        const int c = (int)(q % (sizeof seed / sizeof *seed));
        char t[1500]; size_t n = strlen(seed[c].t);
        memcpy(t, seed[c].t, n);
        for (uint64_t z = 1 + rng() % 3; z--;) {
            const size_t at = rng() % n, l = 1 + rng() % (n - at < 12 ? n - at : 12);
            if (rng() % 3 == 0) t[at] = "<>/=\"'&;()[],:{}0-9$n \n%_"[rng() % 25];
            else if (rng() % 2 && n > l + 20) { memmove(t + at, t + at + l, n - at - l); n -= l; }
            else { const size_t to = rng() % n; char w[12]; memcpy(w, t + at, l); if (n + l < sizeof t) { memmove(t + to + l, t + to, n - to); memcpy(t + to, w, l); n += l; } }
        }
        char *exact = malloc(n + !n), *notes = NULL; memcpy(exact, t, n);          /* no byte more: a reader that goes too far is seen */
        if (!bring(seed[c].f, exact, n, NULL, &notes)) {
            char why[300] = "";
            taken++;
            CHECK(both("damaged file", why) == 1, "%.*s: %s", (int)n, t, why);
            for (int f = W5FILE_GRAPHML; f <= W5FILE_PARENTS; f++) { char *b = give(f, 0, 0, NULL, NULL); free(b); }       /* whatever was accepted can be printed or is refused with words */
        }
        free(exact); free(notes);
    }
    printf("damaged files: %llu, accepted: %llu\n", (unsigned long long)many, (unsigned long long)taken);
    CHECK((taken && taken < many) || many < 50, "damaged files: %llu accepted", (unsigned long long)taken);
}
int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 60;
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    snprintf(path, sizeof path - 40, "%s/files_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    by_hand(); deep(); packed(); tables();
    for (uint64_t k = 0; k < many; k++) round_trip(k);
    damaged_files(many * 40);
    remove(path);
    printf("files: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
