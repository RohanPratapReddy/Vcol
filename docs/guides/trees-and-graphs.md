# Trees, graphs and state machines

Connected data as column types.

> **Status:** draft for version 0.0.0. The commands for graphs and trees were run on Linux.

Columns can hold a whole tree, graph or state machine in each row.

## Trees

```sql
SELECT tree_from_nodes('[{"id":1,"parent":null},{"id":2,"parent":1}]');
-- {"id":1,"children":[{"id":2}]}
```

`tree_children`, `tree_ancestors`, `tree_path`, `tree_height` and others ask it. For a hierarchy that is one large table, a column with the parent and `WITH RECURSIVE` are better.

## Graphs

```sql
CREATE TABLE roads (id int, net graph);
INSERT INTO roads VALUES (1, graph_from_edges('[[1,2],[2,3],[1,3]]'));
SELECT graph_node_count(net), graph_shortest_path(net, 1, 3) FROM roads;
-- 3 | {"path":[1,3],"cost":1}
SELECT * FROM graph_edges((SELECT net FROM roads));
```

A graph is written as `{"nodes": [{"id": 1}], "edges": [{"source": 1, "target": 2}], "directed": true}`. Nodes and edges can have attributes.

## Hyperedges

An edge can connect more than two nodes. This is kept in the file and can be read and written through the packages; the functions for shortest paths and the like work with ordinary edges.

## State machines

A machine has states, events and transitions. **Vcol runs none of its actions**: it only says what the next state would be.

```bash
vcol step orders.vcol waiting --event paid
```

Guards and actions are names. What they mean is up to your program.

## Reading and changing them

The packages give and take them as nested lists and dictionaries. The changes of a tree or graph are stored as steps, so a large graph in which one edge changes costs little. Equal parts within a column are stored once.

## Exchange formats

`vcol import` and `vcol export` know GraphML, node-link JSON, Matrix Market, Newick, Nexus, DOT (export), and tables of nodes and edges:

```bash
vcol import roads.graphml roads.vcol
vcol export roads.vcol roads.dot --to dot
```

`--strict` stops when something has no place in the other format.

---

[Back to the overview](README.md)
