/* graph.h: trees (SPEC 19.16) and graphs (SPEC 19.17) as values of a column. The code is tree.c and graph.c, parts of vcol.c.
 * Vcol keeps a tree or a graph only in its own columns, never as a file or an object of another program. */
#ifndef VCOL_GRAPH_H
#define VCOL_GRAPH_H
#include "../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ---- writing: a column of kind W5I_TREE. rows, valid and ends (nodes of row r: ends[r-1] .. ends[r]) stand in the W5In, the nodes of all trees one after the other here.
 * The nodes of a tree may come in any order. The writer puts them depth first (or breadth first) and keeps the number each one had. */
enum { W5TREE_PARENT, W5TREE_DEPTH, W5TREE_CHILDREN };
enum { W5TREE_AUTO, W5TREE_LINK, W5TREE_LEVELS };
/* an index from the keys to the nodes or edges (SPEC 19.20). AUTO: where one tree or graph has more than 65,536 keys, but not with optimize. ROW: always, for questions about one tree or
 * graph. ALL: always, for questions about one and about all of them. NEVER: the keys are read instead */
enum { W5IDS_AUTO, W5IDS_ROW, W5IDS_ALL, W5IDS_NEVER = -1 };
typedef struct W5TreeIn {
    int given;                              /* which of these say what the tree is: */
    const int64_t *parent;                  /*   number of the parent inside the tree, -1: a root */
    const uint32_t *depth;                  /*   steps from the root, nodes depth first */
    const int64_t *left, *right;            /*   two children each, -1: none. They get the slots 0 and 1 */
    const uint64_t *slot;                   /* place below the parent, or NULL: children stand in the order they are given */
    const W5In *kind;                       /* labels without nulls, or NULL */
    const W5In *key;                        /* the numbers (int64, uint64) or names (text) the nodes have for their owner, different within a tree, or NULL */
    const W5In *fields; uint32_t nfields;   /* the data: columns with one row per node */
    int bfs, many;                          /* 1: breadth first; 1: a row may have several roots */
    int structure;                          /* W5TREE_AUTO: depth for trees of up to 65,536 nodes, else link */
    int reach;                              /* 1: always the jump table (then with link), -1: never, 0: for trees of more than 65,536 nodes */
    int forget_order;                       /* 1: the numbers the nodes had are not kept */
    int find;                               /* W5IDS_..: the index of the keys */
} W5TreeIn;

/* ---- reading */
/* what nodes and edges have beside their place, one row each */
typedef struct {
    int has_kind, has_key; W5Val kind, key;
    W5Val *fields; const uint8_t **names; uint32_t *name_len, nfields;                  /* the names belong to the file */
} W5NodeData;
typedef struct {
    uint64_t rows; uint8_t *valid; uint64_t *ends;      /* valid NULL: no nulls. Nodes of tree q: ends[q-1] .. ends[q] */
    int64_t *parent; uint32_t *depth;                   /* always both: number of the parent inside the tree (-1: a root), steps from the root */
    uint64_t *slot, *order;                             /* NULL: the column has none */
    W5NodeData d;
    int bfs, many;
} W5Tree;
/* whole trees of rows [start, start + count) of column k; every rule of SPEC 19.16 for them is checked. with_fields 0: the structure only (kind, key and fields are left out) */
int w5t_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, int with_fields, W5Tree *o, char *err, size_t errlen);
void w5t_free(W5Tree *t);
/* one tree without reading it: its nodes are rows *first .. *first + *n of the nodes of all trees of this file */
int w5t_nodes(W5R *r, uint32_t k, uint64_t row, uint64_t *first, uint64_t *n, char *err, size_t errlen);
/* the fields of column k: how many, name and values of field j for nodes [first, first + n) as w5t_nodes counts them */
uint32_t w5t_fields(W5R *r, uint32_t k);
const uint8_t *w5t_field_name(W5R *r, uint32_t k, uint32_t j, uint32_t *len);
int w5t_field(W5R *r, uint32_t k, uint32_t j, uint64_t first, uint64_t n, W5Val *o, char *err, size_t errlen);
/* steps in a tree that was read (q: which of its rows, i: the node). Numbers are those inside the tree */
uint64_t w5t_subtree(const W5Tree *t, uint64_t q, uint64_t i);                          /* depth first: the subtree is nodes i .. i + this. 0: breadth first, or no such node */
uint64_t w5t_children(const W5Tree *t, uint64_t q, uint64_t i, uint64_t *out, uint64_t cap);    /* -> how many there are; the first cap of them in out. i = UINT64_MAX: the roots */

/* ---- by the key a node or an edge has for its owner. what 0: the nodes of a tree or a graph, 1: the edges of a graph */
typedef struct { const uint8_t *text; uint64_t len; int64_t number; } W5Id;             /* text NULL: a number; for keys of type u8 its 64 bits */
/* its number in the tree or graph of this row, as the readers count; -1: none has it; -2: an error, also when the key is of another type. With the index three small reads */
int64_t w5r_node(W5R *r, uint32_t k, uint64_t row, int what, const W5Id *id, char *err, size_t errlen);
/* in all rows: row and number of every one that has it, by row. Free both. Fast with an index of the kind ALL, else all keys are read */
int w5r_nodes(W5R *r, uint32_t k, int what, const W5Id *id, uint64_t **rows, uint64_t **nodes, uint64_t *n, char *err, size_t errlen);
/* the same for a table of several segments, and with its changes */
int64_t w5set_node(W5Many *s, uint32_t col, uint64_t row, int what, const W5Id *id, char *err, size_t errlen);
int w5set_nodes(W5Many *s, uint32_t col, int what, const W5Id *id, uint64_t **rows, uint64_t **nodes, uint64_t *n, char *err, size_t errlen);

/* ==== graphs: a column of kind W5I_GRAPH */

/* ---- writing. rows and valid stand in the W5In; nodes and edges of all graphs one after the other here. Numbers of nodes count from 0 inside each graph. Nodes keep their order.
 * Edges keep it in the form LIST; the other forms sort them, and the writer keeps the number each one had */
enum { W5G_PAIRS, W5G_CSR, W5G_CSC, W5G_IDS, W5G_MEMBERS };
enum { W5G_AUTO, W5G_LIST, W5G_OUT, W5G_IN, W5G_BOTH };                 /* AUTO: OUT when the edges of directed graphs come sorted, else LIST */
enum { W5G_DIRECTED, W5G_UNDIRECTED, W5G_MIXED };
enum { W5G_NEITHER, W5G_LEAVES, W5G_ARRIVES };                          /* a member of an edge: its source, its target */
typedef struct W5GraphIn {
    const uint64_t *node_ends, *edge_ends;  /* nodes of graph r: node_ends[r-1] .. node_ends[r] */
    int given;                              /* which of these say where the edges are: */
    const int64_t *source, *target;         /*   PAIRS */
    const int64_t *start, *other;           /*   CSR (other = target), CSC (other = source): for every graph its nodes + 1 starts, counted from 0, then as many others as edges */
    const W5In *source_id, *target_id;      /*   IDS: keys of nodes, of the type of node_key */
    const uint64_t *member_ends;            /*   MEMBERS: edges with any number of nodes, also 0, 1 or 2 (SPEC 19.21). Members of edge e of all graphs: member_ends[e-1] .. member_ends[e]. */
    const int64_t *member;                  /*     one node for each member, */
    const W5In *member_id;                  /*     or its key */
    const uint8_t *side;                    /*     W5G_NEITHER, W5G_LEAVES, W5G_ARRIVES for each member, or NULL: all neither. Edges without direction have no sides */
    const W5In *member_fields; uint32_t n_member_fields;
    int directed; const uint8_t *mixed;     /* MIXED: 1 or 0 per edge */
    int form, forget_order;
    const W5In *node_kind, *node_key, *node_fields; uint32_t n_node_fields;
    const W5In *edge_kind, *edge_key, *edge_fields; uint32_t n_edge_fields;
    int node_find, edge_find;               /* W5IDS_..: the indexes of the keys */
} W5GraphIn;

/* ---- reading */
typedef struct {
    uint64_t rows; uint8_t *valid; uint64_t *node_ends, *edge_ends;
    int64_t *source, *target;                           /* always both, in the order of the file. Undirected edges: source <= target */
    uint64_t *out, *in, *back;                          /* as stored, or NULL: per node the end of its leaving and arriving edges, and the edges sorted by target */
    uint64_t *order; uint8_t *mixed;                    /* the number each edge had, or NULL; MIXED only */
    W5NodeData nodes, edges;
    int form, directed;
    int wide;                                           /* 1: edges with any number of nodes. Then source and target are NULL, and these are there: */
    uint64_t *member_ends;                              /*   per edge of all rows read: the end of its members */
    int64_t *member; uint8_t *side;                     /*   per member: the node; W5G_NEITHER .. (NULL: no edge has a direction) */
    W5NodeData members;                                 /*   fields only. in and back count members then, not edges */
} W5Graph;
/* whole graphs of rows [start, start + count) of column k; every rule of SPEC 19.17 for them is checked. with_fields 0: the structure only */
int w5g_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, int with_fields, W5Graph *o, char *err, size_t errlen);
void w5g_free(W5Graph *g);
/* the edges at one node, without reading the graph. incoming 0: those that leave it, 1: those that arrive. edge: their numbers in the graph, other: the node at the other end; free both.
 * The form must answer it: OUT and BOTH for leaving, IN and BOTH for arriving edges; else -1 with "not indexed" in err. The neighbours in an undirected graph are both answers together */
int w5g_near(W5R *r, uint32_t k, uint64_t row, uint64_t node, int incoming, uint64_t **edge, uint64_t **other, uint64_t *n, char *err, size_t errlen);
/* the same for edges with any number of nodes, in the form IN: every member that is this node, by edge: the edge, and its side; free both. An edge in which the node stands twice comes twice */
int w5g_touching(W5R *r, uint32_t k, uint64_t row, uint64_t node, uint64_t **edge, uint8_t **side, uint64_t *n, char *err, size_t errlen);

/* whole trees or graphs of a table, its changes included, as the writer takes them: trees with parent, graphs with source and target or with member_ends, member and side; nodes and edges in the order
 * in which they were given. rows NULL: 0 .. n. Lives as long as keep and s */
int w5set_arrays(W5Many *s, uint32_t col, const uint64_t *rows, uint64_t n, W5In *o, W5Keep *keep, char *err, size_t errlen);

/* ---- libraries that keep an edge without direction as two edges, one each way (PyTorch Geometric, DGL) */
/* 1: the m edges are sorted by source and target, none stands there twice, and each has its other way with the same data in f. Then keep[e] is 1 for the edges with source <= target: with these as
 * edges without direction, w5g_twice gives back all of them in the same order. 0: that is not so. -1: a node that is not one of them, or no memory */
int w5g_once(const int64_t *source, const int64_t *target, uint64_t m, uint64_t nodes, const W5In *f, uint32_t nf, uint8_t *keep, char *err, size_t errlen);
/* m edges -> both ways of those without direction (directed NULL: all; else directed[e] is 0), sorted by source, target and their old number, which is in edge. Room for 2 m each; *n: how many */
int w5g_twice(const int64_t *source, const int64_t *target, uint64_t m, uint64_t nodes, const uint8_t *directed, int64_t *s, int64_t *t, int64_t *edge, uint64_t *n, char *err, size_t errlen);

/* ==== trees and graphs in the files of other programs. Inside a .vcol file there is only the layout of Vcol; these texts are read and made at the border.
 * OBJECTS and behind it: objects of Python, Java, JavaScript and Go as their programs dump them, read as graphs and never written; nothing in them is run, imported or looked up by its name (pickle.c);
 * OBJECTS finds out which it is where the bytes say so.
 * NODELINK: JSON of NetworkX and D3; NESTED: JSON objects with a list of children; MTX: Matrix Market; DOT is only written; EDGES, NODES and PARENTS are CSV tables, for reading see below */
enum { W5FILE_NONE, W5FILE_GRAPHML, W5FILE_NODELINK, W5FILE_MTX, W5FILE_NESTED, W5FILE_NEWICK, W5FILE_NEXUS, W5FILE_DOT, W5FILE_EDGES, W5FILE_NODES, W5FILE_PARENTS,
       W5FILE_OBJECTS, W5FILE_PICKLE, W5FILE_MARSHAL, W5FILE_JAVA, W5FILE_V8, W5FILE_GOB };
typedef struct {
    const char *id, *source, *target, *parent, *nodes, *edges, *children;       /* names of columns or JSON members; NULL: the usual ones */
    const char *weight, *name, *length;     /* fields: the value of a matrix, the name and the length of a Newick node */
    int directed;                           /* where the text does not say it: 1 directed, -1 not, 0 as the format has it */
    int strict;                             /* 1: what has no place on the other side is an error, not a note */
} W5FileOpt;
int w5_file_format(const char *word, const char *path);                                 /* "graphml", "node-link" ..; word NULL: by the ending of path, also before .gz and .zst. 0: none */
int w5_file_is_tree(int format);                                                        /* 1 trees, 0 graphs, 2 both */
/* a text, also gzip or zstd -> cols[0]: the column "tree" or "graph", one row for each; cols[1], when ncols is 2: "about", data of the tree or graph itself as JSON. notes (or NULL): what was changed or
 * left out, a line for each, NULL when nothing; free it. The columns live as long as keep */
int w5_graph_parse(int format, const uint8_t *text, uint64_t n, const W5FileOpt *opt, W5In *cols, uint32_t *ncols, W5Keep *keep, char **notes, char *err, size_t errlen);
/* the column that goes into such a text: the one with this name, or with NULL the only one that fits. -1: none, or several */
int64_t w5_file_column(W5Many *s, int format, const char *name, char *err, size_t errlen);
/* rows of a stored column -> such a text; free it. The column "about" of the table goes with them */
int w5_graph_print(int format, W5Many *s, uint32_t col, uint64_t row, uint64_t count, const W5FileOpt *opt, uint8_t **text, uint64_t *n, char **notes, char *err, size_t errlen);
/* one graph from a table of edges and one of nodes (NULL: who stands in an edge is a node), one tree from a table with the id of each parent (null: a root). The other columns become fields, with their types */
int w5_graph_of_tables(const W5In *edges, uint32_t ne, const W5In *nodes, uint32_t nn, const W5FileOpt *opt, W5In *o, W5Keep *keep, char *err, size_t errlen);
int w5_tree_of_table(const W5In *cols, uint32_t n, const W5FileOpt *opt, W5In *o, W5Keep *keep, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
