# Trees and graphs: `utils/graphs/graph.h`

Connected data.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Trees, graphs, state machines and code are types of columns. Programs write them from JSON with `w5_nested_json` in `vcol.h`, one text per row, and read them as JSON with the functions for [tables](tables.md). The shapes of the JSON stand under [Data types](../data-types.md#special-types).

### Inside the library: `utils/graphs/graph.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum { W5TREE_PARENT, W5TREE_DEPTH, W5TREE_CHILDREN };
enum { W5TREE_AUTO, W5TREE_LINK, W5TREE_LEVELS };

/* an index from the keys to the nodes or edges. AUTO: where one tree or graph has more than 65,536 keys,
 * but not with optimize. ROW: always, for questions about one tree or graph. ALL: always, for questions
 * about one and about all of them. NEVER: the keys are read instead */
enum { W5IDS_AUTO, W5IDS_ROW, W5IDS_ALL, W5IDS_NEVER = -1 };

typedef struct W5TreeIn {
    int given;                              /* which of these say what the tree is: */
    const int64_t *parent;                  /*   number of the parent inside the tree, -1: a root */
    const uint32_t *depth;                  /*   steps from the root, nodes depth first */
    const int64_t *left, *right;            /*   two children each, -1: none. They get the slots 0 and 1 */
    /* place below the parent, or NULL: children stand in the order they are given */
    const uint64_t *slot;
    const W5In *kind;                       /* labels without nulls, or NULL */
    /* the numbers (int64, uint64) or names (text) the nodes have for their owner, different within a tree,
     * or NULL */
    const W5In *key;
    const W5In *fields; uint32_t nfields;   /* the data: columns with one row per node */
    int bfs, many;                          /* 1: breadth first; 1: a row may have several roots */
    int structure;                          /* W5TREE_AUTO: depth for trees of up to 65,536 nodes, else link */
    /* 1: always the jump table (then with link), -1: never, 0: for trees of more than 65,536 nodes */
    int reach;
    int forget_order;                       /* 1: the numbers the nodes had are not kept */
    int find;                               /* W5IDS_..: the index of the keys */
} W5TreeIn;

enum { W5G_PAIRS, W5G_CSR, W5G_CSC, W5G_IDS, W5G_MEMBERS };

/* AUTO: OUT when the edges of directed graphs come sorted, else LIST */
enum { W5G_AUTO, W5G_LIST, W5G_OUT, W5G_IN, W5G_BOTH };

enum { W5G_DIRECTED, W5G_UNDIRECTED, W5G_MIXED };

/* a member of an edge: its source, its target */
enum { W5G_NEITHER, W5G_LEAVES, W5G_ARRIVES };

typedef struct W5GraphIn {
    const uint64_t *node_ends, *edge_ends;  /* nodes of graph r: node_ends[r-1] .. node_ends[r] */
    int given;                              /* which of these say where the edges are: */
    const int64_t *source, *target;         /*   PAIRS */
    /* CSR (other = target), CSC (other = source): for every graph its nodes + 1 starts, counted from 0,
     * then as many others as edges */
    const int64_t *start, *other;
    const W5In *source_id, *target_id;      /*   IDS: keys of nodes, of the type of node_key */
    /* MEMBERS: edges with any number of nodes, also 0, 1 or 2. Members of edge e of all graphs:
     * member_ends[e-1] .. member_ends[e]. */
    const uint64_t *member_ends;
    const int64_t *member;                  /*     one node for each member, */
    const W5In *member_id;                  /*     or its key */
    /* W5G_NEITHER, W5G_LEAVES, W5G_ARRIVES for each member, or NULL: all neither. Edges without direction
     * have no sides */
    const uint8_t *side;
    const W5In *member_fields; uint32_t n_member_fields;
    int directed; const uint8_t *mixed;     /* MIXED: 1 or 0 per edge */
    int form, forget_order;
    const W5In *node_kind, *node_key, *node_fields; uint32_t n_node_fields;
    const W5In *edge_kind, *edge_key, *edge_fields; uint32_t n_edge_fields;
    int node_find, edge_find;               /* W5IDS_..: the indexes of the keys */
} W5GraphIn;
```

## Building

```c
/* trees, graphs, state machines or code (kind: W5I_TREE, W5I_GRAPH, W5I_MACHINE, W5I_CODE) from JSON, one
 * text per row, in the shapes in which Vcol shows them. The types of the fields come from their values, or
 * from types: a JSON object {"field": "i8".."u64", "f32", "f64", "bool", "text" or "json"}, NULL: none
 * given; "nodes.field" where two parts have the name */
int w5_nested_json(const W5In *texts, int kind, const char *types, size_t types_len, W5In *o, W5Keep *keep,
    char *err, size_t errlen);
```

### Inside the library: `utils/statemachine/statemachine.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum { W5SM_STATES, W5SM_TRANSITIONS, W5SM_EVENTS, W5SM_FUNCTIONS, W5SM_VARIABLES, W5SM_PARTS };

/* what a state is, added up */
enum { W5SM_START = 1, W5SM_END = 2, W5SM_FAULT = 4 };

/* where a transition goes */
enum { W5SM_FIXED, W5SM_PREVIOUS, W5SM_BY_EVENT };

/* what sets it off. NOTHING: only its guard */
enum { W5SM_ON_EVENT, W5SM_ON_VALUE, W5SM_ON_TIME, W5SM_ON_NOTHING };

/* what a function is for */
enum { W5SM_GUARD, W5SM_ACTION, W5SM_ENTER, W5SM_STAY, W5SM_EXIT };

/* what to do about an event that fits nothing, and about a function that failed */
enum { W5SM_IGNORE, W5SM_ERROR, W5SM_TO_FAULT };

typedef struct W5MachineIn {
    /* part p of machine r: ends[p][r-1] .. ends[p][r]. NULL: no machine has any (states: never) */
    const uint64_t *ends[W5SM_PARTS];
    /* IGNORE, ERROR or TO_FAULT (then every machine needs a fault state) */
    int unfit, failed;
    const W5In *state_name; const uint8_t *state_is;                    /* exactly one START in every machine */
    const int64_t *enter, *stay, *exit;                                 /* functions, or NULL */
    /* the data of states with its starting values; null where a state does not have it */
    const W5In *state_fields; uint32_t n_state_fields;
    /* transitions, in any order. The writer sorts them by source, then priority (then as given);
        those from any state come last. It keeps the number each one had */
    /* source -1: any state. target -1: goes says where */
    const int64_t *source, *target;
    const uint8_t *goes, *on;                                           /* NULL: all FIXED; all ON_EVENT */
    /* event: with ON_EVENT, and only then */
    const int64_t *event, *guard, *action;
    /* with ON_VALUE, null everywhere else. valid NULL: every transition has one */
    const W5In *value;
    /* nanoseconds, more than 0, with ON_TIME; else 0 */
    const uint64_t *after;
    /* lower is tried first. reenter 1: exit and enter run even when the state stays the same */
    const uint64_t *priority; const uint8_t *reenter;
    const W5In *transition_fields; uint32_t n_transition_fields;
    /* payload: JSON documents, {"field": "type"}, or null */
    const W5In *event_name; const uint8_t *internal; const W5In *payload;
    const W5In *function_name; const uint8_t *function_for;             /* GUARD .. EXIT */
    const W5In *variable_name, *variable_start;                         /* starting values: JSON documents */
} W5MachineIn;
```

### Inside the library: `utils/graphs/code.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

Code is stored to be looked at. Nothing runs it.

```c
enum { W5C_METHODS, W5C_WORDS, W5C_CATCHES, W5C_NAMES, W5C_CONSTANTS, W5C_PARTS };

/* a word: 0x1F ("inert foreign code") | op 8 bits | kind 8 | 0 8 bits | number 32 */
#define W5C_WORD(op, kind,
    number) (0x1Full << 56 | (uint64_t)(op) << 48 | (uint64_t)(kind) << 40 | (uint32_t)(number))

#define W5C_OP(w) ((unsigned)((w) >> 48 & 0xFF))
#define W5C_KIND(w) ((unsigned)((w) >> 40 & 0xFF))
#define W5C_NUMBER(w) ((uint32_t)(w))

/* a distance to another word as a number: 0, -1, 1, -2, 2 .. are 0, 1, 2, 3, 4 */
#define W5C_FAR(n) ((n) & 1 ? -(int64_t)(((uint64_t)(n) + 1) >> 1) : (int64_t)((n) >> 1))

typedef struct W5CodeIn {
    /* part p of bundle r: ends[p][r-1] .. ends[p][r]. NULL: none has any (methods: never) */
    const uint64_t *ends[W5C_PARTS];
    const W5In *about;                          /* one JSON document for each bundle, or NULL */
    /* for each method: its name, a text; a JSON document; its source text. The last two may be NULL */
    const W5In *name, *method_about, *source;
    /* 4 for each method: where its words, catches, names and constants end inside the bundle */
    const uint64_t *to;
    const uint64_t *word, *line;                /* line: 0 unknown; NULL: all unknown */
    /* 5 for each: from, to (behind the last), handler: words of the method; depth; 0 or 1 */
    const uint64_t *catches;
    const W5In *names, *constant;               /* texts; JSON documents, null where inner says something */
    /* -1, or the constant is this method of the bundle, one behind its own. NULL: all -1 */
    const int64_t *inner;
} W5CodeIn;
```

## Reading

### Inside the library: `utils/graphs/graph.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* what nodes and edges have beside their place, one row each */
typedef struct {
    int has_kind, has_key; W5Val kind, key;
    /* the names belong to the file */
    W5Val *fields; const uint8_t **names; uint32_t *name_len, nfields;
} W5NodeData;

typedef struct {
    /* valid NULL: no nulls. Nodes of tree q: ends[q-1] .. ends[q] */
    uint64_t rows; uint8_t *valid; uint64_t *ends;
    /* always both: number of the parent inside the tree (-1: a root), steps from the root */
    int64_t *parent; uint32_t *depth;
    uint64_t *slot, *order;                             /* NULL: the column has none */
    W5NodeData d;
    int bfs, many;
} W5Tree;

/* whole trees of rows [start, start + count) of column k; every rule of the file format for them is
 * checked. with_fields 0: the structure only (kind, key and fields are left out) */
int w5t_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, int with_fields, W5Tree *o, char *err,
    size_t errlen);

void w5t_free(W5Tree *t);

/* one tree without reading it: its nodes are rows *first .. *first + *n of the nodes of all trees of this
 * file */
int w5t_nodes(W5R *r, uint32_t k, uint64_t row, uint64_t *first, uint64_t *n, char *err, size_t errlen);

/* the fields of column k: how many, name and values of field j for nodes [first, first + n) as w5t_nodes
 * counts them */
uint32_t w5t_fields(W5R *r, uint32_t k);

const uint8_t *w5t_field_name(W5R *r, uint32_t k, uint32_t j, uint32_t *len);
int w5t_field(W5R *r, uint32_t k, uint32_t j, uint64_t first, uint64_t n, W5Val *o, char *err, size_t errlen);

/* steps in a tree that was read (q: which of its rows, i: the node). Numbers are those inside the tree -
 * depth first: the subtree is nodes i .. i + this. 0: breadth first, or no such node */
uint64_t w5t_subtree(const W5Tree *t, uint64_t q, uint64_t i);

/* -> how many there are; the first cap of them in out. i = UINT64_MAX: the roots */
uint64_t w5t_children(const W5Tree *t, uint64_t q, uint64_t i, uint64_t *out, uint64_t cap);

/* text NULL: a number; for keys of type u8 its 64 bits */
typedef struct { const uint8_t *text; uint64_t len; int64_t number; } W5Id;

/* its number in the tree or graph of this row, as the readers count; -1: none has it; -2: an error, also
 * when the key is of another type. With the index three small reads */
int64_t w5r_node(W5R *r, uint32_t k, uint64_t row, int what, const W5Id *id, char *err, size_t errlen);

/* in all rows: row and number of every one that has it, by row. Free both. Fast with an index of the kind
 * ALL, else all keys are read */
int w5r_nodes(W5R *r, uint32_t k, int what, const W5Id *id, uint64_t **rows, uint64_t **nodes, uint64_t *n,
    char *err, size_t errlen);

/* the same for a table of several segments, and with its changes */
int64_t w5set_node(W5Many *s, uint32_t col, uint64_t row, int what, const W5Id *id, char *err, size_t errlen);

int w5set_nodes(W5Many *s, uint32_t col, int what, const W5Id *id, uint64_t **rows, uint64_t **nodes,
    uint64_t *n, char *err, size_t errlen);

typedef struct {
    uint64_t rows; uint8_t *valid; uint64_t *node_ends, *edge_ends;
    /* always both, in the order of the file. Undirected edges: source <= target */
    int64_t *source, *target;
    /* as stored, or NULL: per node the end of its leaving and arriving edges, and the edges sorted by
     * target */
    uint64_t *out, *in, *back;
    uint64_t *order; uint8_t *mixed;                    /* the number each edge had, or NULL; MIXED only */
    W5NodeData nodes, edges;
    int form, directed;
    /* 1: edges with any number of nodes. Then source and target are NULL, and these are there: */
    int wide;
    /* per edge of all rows read: the end of its members */
    uint64_t *member_ends;
    /* per member: the node; W5G_NEITHER .. (NULL: no edge has a direction) */
    int64_t *member; uint8_t *side;
    /* fields only. in and back count members then, not edges */
    W5NodeData members;
} W5Graph;

/* whole graphs of rows [start, start + count) of column k; every rule of the file format for them is
 * checked. with_fields 0: the structure only */
int w5g_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, int with_fields, W5Graph *o, char *err,
    size_t errlen);

void w5g_free(W5Graph *g);

/* the edges at one node, without reading the graph. incoming 0: those that leave it, 1: those that arrive.
 * edge: their numbers in the graph, other: the node at the other end; free both. The form must answer it:
 * OUT and BOTH for leaving, IN and BOTH for arriving edges; else -1 with "not indexed" in err. The
 * neighbours in an undirected graph are both answers together */
int w5g_near(W5R *r, uint32_t k, uint64_t row, uint64_t node, int incoming, uint64_t **edge, uint64_t **other,
    uint64_t *n, char *err, size_t errlen);

/* the same for edges with any number of nodes, in the form IN: every member that is this node, by edge:
 * the edge, and its side; free both. An edge in which the node stands twice comes twice */
int w5g_touching(W5R *r, uint32_t k, uint64_t row, uint64_t node, uint64_t **edge, uint8_t **side, uint64_t *n,
    char *err, size_t errlen);

/* whole trees or graphs of a table, its changes included, as the writer takes them: trees with parent,
 * graphs with source and target or with member_ends, member and side; nodes and edges in the order in
 * which they were given. rows NULL: 0 .. n. Lives as long as keep and s */
int w5set_arrays(W5Many *s, uint32_t col, const uint64_t *rows, uint64_t n, W5In *o, W5Keep *keep, char *err,
    size_t errlen);
```

### Inside the library: `utils/statemachine/statemachine.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
typedef struct {
    uint64_t rows; uint8_t *valid; uint64_t *ends[W5SM_PARTS];          /* always all five */
    /* key: the names. Fields of states and transitions */
    W5NodeData part[W5SM_PARTS];
    uint8_t *state_is; int64_t *enter, *stay, *exit;                    /* functions, -1: none */
    /* transitions, -1: none (source: any state) */
    int64_t *source, *target, *event, *guard, *action;
    /* per state: the end of its own transitions. Behind the last one stand those from any state */
    uint64_t *out;
    /* priority and order NULL: the file has none; the order of the rows is the priority */
    uint8_t *goes, *on, *reenter; uint64_t *after, *priority, *order;
    int has_value, has_payload, has_start; W5Val value, payload, start;
    uint8_t *internal, *function_for;
    int unfit, failed;
} W5Machine;

/* whole machines of rows [start, start + count) of column k; every rule of the file format is checked */
int w5sm_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Machine *o, char *err, size_t errlen);

/* one machine of a table or of a folder of files, as it is now: from the segment or the change that holds
 * it. Its number in *o is 0 */
int w5sm_of_row(W5Many *s, uint32_t col, uint64_t row, W5Machine *o, char *err, size_t errlen);

void w5sm_free(W5Machine *m);

/* the number of a name in a part, or -1 */
int64_t w5sm_find(const W5Machine *m, uint64_t q, int part, const char *name, size_t len);

typedef struct {
    /* ON_EVENT: event. ON_VALUE: value, as JSON writes it ("\"paid\"", "42"). ON_TIME: waited. ON_NOTHING */
    int on;
    int64_t event; const char *value; size_t value_len;
    uint64_t waited;                            /* nanoseconds in this state so far */
} W5MachineGot;

/* the first transition that fits: those of the state by priority, then those from any state. behind: -1,
 * or the transition this gave before, when its guard said no. -> its number, -1: none fits (unfit says
 * what to do), -2: no such machine, state or transition. An end state has none */
int64_t w5sm_next(const W5Machine *m, uint64_t q, int64_t state, const W5MachineGot *got, int64_t behind);

/* the state after it; functions to call, in this order, -1: none */
typedef struct { int64_t state, previous; int64_t exit, action, enter, stay; } W5MachineStep;

/* what transition t does in this state. previous: -1 at the start; chosen: the state that the event names
 * (BY_EVENT). -> 0, or -1 with err: there is no such state to go to */
int w5sm_go(const W5Machine *m, uint64_t q, int64_t t, int64_t state, int64_t previous, int64_t chosen,
    W5MachineStep *o, char *err, size_t errlen);

/* what is allowed but looks like a mistake. states[k] = 1: no way leads there from the start;
 * transitions[k] = 1: one before it always fits first and has no guard (values are not compared). Room for
 * as many as the machine has of each. -> how many ones, -1: no such machine */
int64_t w5sm_doubts(const W5Machine *m, uint64_t q, uint8_t *states, uint8_t *transitions);
```

### Inside the library: `utils/graphs/code.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
typedef struct {
    uint64_t rows; uint8_t *valid; uint64_t *ends[W5C_PARTS];
    int has_about, has_method_about, has_source;
    W5Val about, name, method_about, source, names, constant;
    uint64_t *to, *word, *line, *catches;       /* line NULL: the file has none */
    int64_t *inner;
} W5Code;

/* bundles of rows [start, start + count) of column k. Every method was verified, or nothing is given */
int w5c_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Code *o, char *err, size_t errlen);

void w5c_free(W5Code *c);

/* the rules of one method -> 0 and the most values its pile holds, or -1 with err */
int w5c_verify(const uint64_t *word, uint64_t n, const uint64_t *catches, uint64_t ncatches, uint64_t names,
    uint64_t constants, uint32_t *most, char *err, size_t errlen);

/* "get local", or NULL: no such word */
const char *w5c_word_name(uint64_t word, char out[48]);

/* for people: the methods of row `row` (name: only this one, and then its words), touches: what they would
 * reach for: modules, global names, methods they call. Control characters are escaped */
int w5c_print(W5Many *s, uint32_t col, uint64_t row, const char *name, int touches, WJBuf *out, char *err,
    size_t errlen);
```

## Changing

A tree or a graph is one value. It is changed by writing the row again with `w5_update_rows`. With versions, only what differs is kept of the old one.

### Inside the library: `utils/graphs/graph.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
/* 1: the m edges are sorted by source and target, none stands there twice, and each has its other way with
 * the same data in f. Then keep[e] is 1 for the edges with source <= target: with these as edges without
 * direction, w5g_twice gives back all of them in the same order. 0: that is not so. -1: a node that is not
 * one of them, or no memory */
int w5g_once(const int64_t *source, const int64_t *target, uint64_t m, uint64_t nodes, const W5In *f,
    uint32_t nf, uint8_t *keep, char *err, size_t errlen);

/* m edges -> both ways of those without direction (directed NULL: all; else directed[e] is 0), sorted by
 * source, target and their old number, which is in edge. Room for 2 m each; *n: how many */
int w5g_twice(const int64_t *source, const int64_t *target, uint64_t m, uint64_t nodes,
    const uint8_t *directed, int64_t *s, int64_t *t, int64_t *edge, uint64_t *n, char *err, size_t errlen);
```

## Conversion

Other formats go in and out with [`vcol import-graph`](../cli/convert.md#vcol-import) and [`vcol export-graph`](../cli/convert.md#vcol-export).

### Inside the library: `utils/graphs/graph.h`

> These functions are inside the library. `make install` does not install this header: programs use the calls above, and only code that is built together with the source tree uses these.

```c
enum { W5FILE_NONE, W5FILE_GRAPHML, W5FILE_NODELINK, W5FILE_MTX, W5FILE_NESTED, W5FILE_NEWICK, W5FILE_NEXUS,
    W5FILE_DOT, W5FILE_EDGES, W5FILE_NODES, W5FILE_PARENTS,
       W5FILE_OBJECTS, W5FILE_PICKLE, W5FILE_MARSHAL, W5FILE_JAVA, W5FILE_V8, W5FILE_GOB };

typedef struct {
    /* names of columns or JSON members; NULL: the usual ones */
    const char *id, *source, *target, *parent, *nodes, *edges, *children;
    /* fields: the value of a matrix, the name and the length of a Newick node */
    const char *weight, *name, *length;
    /* where the text does not say it: 1 directed, -1 not, 0 as the format has it */
    int directed;
    int strict;                             /* 1: what has no place on the other side is an error, not a note */
} W5FileOpt;

/* "graphml", "node-link" ..; word NULL: by the ending of path, also before .gz and .zst. 0: none */
int w5_file_format(const char *word, const char *path);

/* 1 trees, 0 graphs, 2 both */
int w5_file_is_tree(int format);

/* a text, also gzip or zstd -> cols[0]: the column "tree" or "graph", one row for each; cols[1], when
 * ncols is 2: "about", data of the tree or graph itself as JSON. notes (or NULL): what was changed or left
 * out, a line for each, NULL when nothing; free it. The columns live as long as keep */
int w5_graph_parse(int format, const uint8_t *text, uint64_t n, const W5FileOpt *opt, W5In *cols,
    uint32_t *ncols, W5Keep *keep, char **notes, char *err, size_t errlen);

/* the column that goes into such a text: the one with this name, or with NULL the only one that fits. -1:
 * none, or several */
int64_t w5_file_column(W5Many *s, int format, const char *name, char *err, size_t errlen);

/* rows of a stored column -> such a text; free it. The column "about" of the table goes with them */
int w5_graph_print(int format, W5Many *s, uint32_t col, uint64_t row, uint64_t count, const W5FileOpt *opt,
    uint8_t **text, uint64_t *n, char **notes, char *err, size_t errlen);

/* one graph from a table of edges and one of nodes (NULL: who stands in an edge is a node), one tree from
 * a table with the id of each parent (null: a root). The other columns become fields, with their types */
int w5_graph_of_tables(const W5In *edges, uint32_t ne, const W5In *nodes, uint32_t nn, const W5FileOpt *opt,
    W5In *o, W5Keep *keep, char *err, size_t errlen);

int w5_tree_of_table(const W5In *cols, uint32_t n, const W5FileOpt *opt, W5In *o, W5Keep *keep, char *err,
    size_t errlen);
```

---

[Back to the overview](README.md)
