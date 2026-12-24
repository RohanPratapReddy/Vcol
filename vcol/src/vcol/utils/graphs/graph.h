/* graph.h: trees as values of a column (SPEC 19.16). Graphs follow. The code is tree.c, a part of vcol.c.
 * Vcol keeps a tree only in its own columns, never as a file or an object of another program. */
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
} W5TreeIn;

/* ---- reading */
typedef struct {
    uint64_t rows; uint8_t *valid; uint64_t *ends;      /* valid NULL: no nulls. Nodes of tree q: ends[q-1] .. ends[q] */
    int64_t *parent; uint32_t *depth;                   /* always both: number of the parent inside the tree (-1: a root), steps from the root */
    uint64_t *slot, *order;                             /* NULL: the column has none */
    int has_kind, has_key; W5Val kind, key;
    W5Val *fields; const uint8_t **names; uint32_t *name_len, nfields;                  /* the names belong to the file */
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

#ifdef __cplusplus
}
#endif
#endif
