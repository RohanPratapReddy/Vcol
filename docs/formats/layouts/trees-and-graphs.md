# Trees, graphs and state machines

How values with nodes and edges are stored.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

A tree, a graph or a state machine is one value of a column. Its nodes, edges and states are rows of child spaces, so they are packed and searched like any other column.

## Trees

Dtype `0xED`. One row of the column is one tree, or a forest where the settings allow it. The column has element 0, rank 0 and no rows of its own. Its nodes are rows of a child space `N`: node `i` of the tree in row `r` is row `first + i` of `N`, with `first` = the end before `r`. `n` is the number of nodes of a tree. Child columns:

| child | role | space | column | |
|---|---|---|---|---|
| valid | 1 | that of the tree | `u1`, 0 or 1 | when a row is null. A null has no nodes. A tree without nodes is not null |
| ends | 2 | that of the tree | `u8` | always; the ends column of `N` |
| link | 15 | `N` | `u1` `u2` `u4` `u8` | how many nodes back the parent is, 0 for a root |
| depth | 31 | `N` | `u1` `u2` `u4` | number of steps from the root, 0 for a root. Only with order `dfs` |
| reach | 16 | `N` | `u1` .. `u8`, optional, only beside link | `dfs`: nodes of the subtree, the node itself included. `bfs`: end of the children of this node, as a node number |
| kind | 17 | `N` | nominal or ordinal, no nulls, optional | the kind of the node |
| slot | 18 | `N` | `u1` .. `u8`, optional | place below the parent, where places can be empty |
| key | 19 | `N` | `i8`, `u8` or text, nulls allowed, optional | the number or name that the node has for its owner |
| order | 9 | `N` | `u1` .. `u8`, optional | the number the node had where it came from |
| keys | 10 | that of the tree | optional, only beside key | index from the keys to the nodes ([From own ids to nodes and edges](#from-own-ids-to-nodes-and-edges)); nodes and edges of graphs may have it too |
| a field | 0 | `N` | any type | the data of the nodes; the label of the name (after the last zero byte) is the name of the field |

Exactly one of link and depth is there. Every role but 0 stands at most once, every other role is refused. The structure columns (all but kind, key and fields) have dtype = element, rank 0, no tail, no nulls and no children; `N` is the parent space's child. The key has no tail. Names of fields are UTF-8, not empty, and differ within the column. Roles 15, 16, 18 and 31 stand under trees only, 17 and 19 also in graphs ([Graphs](#graphs)).

*Settings:* the tail is exactly the text `{"tree": 1, "order": "O", "roots": "R"}` with `O` = `dfs` or `bfs` and `R` = `one` or `many`. Every other tail is refused, so later additions are never misread.

*Order of the nodes.* `dfs`: a node, then its first child with everything below it, then the next child. `bfs`: all roots, then the children of node 0, of node 1 and so on. Children of one node stand in their order; roots likewise.

*Rules for every tree that is read,* with `p(i) = i - link[i]` for nodes that are no roots:
1. `link[i] <= i`. Node 0 is a root. With roots `one` it is the only one.
2. `dfs` with link: `p(i)` is `i - 1` or an ancestor of it. With depth: `depth[0] = 0` and `depth[i] <= depth[i - 1] + 1`; the parent is the last node before `i` with `depth[i] - 1`.
3. `bfs`: no root after a node that is none, and `p(i)` never falls.
4. Slots of the children of one node rise strictly; so do those of the roots.
5. The numbers in order are 0 .. `n - 1`, each once.

*Verify* also checks that reach is what link says and that no key stands twice in one tree (nulls do not count).

A tree has less than 2^40 nodes. A tree can be a field of a table or of another tree. A safe file ([Safe files](safe-class.md)) holds no trees. A program walks a tree without recursion: a chain may be as long as the tree.

*Writer* (informative). Depth is smaller than link, link finds a parent in one step: depth for `dfs` when no tree has more than 65,536 nodes, else link, and then also reach. Elements are the smallest that hold their numbers. As a value for people and for JSON a tree is `{"kind": .., "id": .., "slot": .., fields .., "children": [..]}`; `children` is left out at a leaf; a forest and a tree without nodes are a list. Where a field has one of these four names, the member that belongs to the structure gets a `$` in front.

*Tables that change* (informative, [Trees](#trees) to [State machines](#state-machines)). Trees, graphs and state machines are changed as whole values: append, update, delete, restore and compaction read them into the arrays the writer takes, with every node, edge and transition under the number its owner gave it, and write them again. Fields that only some rows have are null in the others. Rows are refused when they could not stand in one column with those that are there: a field, key or value of another type, kinds in some and none in others, state machines with other settings. Old versions keep these values whole, never as differences. A member of the JSON whose name a field has too gets one `$` more than any field `$..$name`.

## Graphs

Dtype `0xEE`. One row of the column is one graph. The column has element 0, rank 0 and no rows of its own; space `P`. Children: *valid* (role 1, as for trees), and exactly one *nodes* (role 20) and one *edges* (role 21). These two have dtype `0xEC`, element 0, rank 0, no tail, no nulls, space `P`, and each its own *ends* (role 2, `u8`) with a child space: `V` for the nodes, `E` for the edges. A null graph has no nodes and no edges; an empty one is not null.

*Settings:* the tail is exactly the text `{"graph": 2, "form": "F", "directed": D}` with `F` = `list`, `out`, `in` or `both` and `D` = `true`, `false` or `"mixed"`. Every other tail is refused, but for the one of [Edges with any number of nodes](#edges-with-any-number-of-nodes).

| child of | role | space | column | forms |
|---|---|---|---|---|
| nodes: out | 24 | `V` | `u1` .. `u8`: end of the edges that leave this node | `out`, `both` |
| nodes: in | 25 | `V` | `u1` .. `u8`: end of the edges that arrive at this node | `in`, `both` |
| edges: source | 22 | `E` | `u1` .. `u8`: number of a node | `list`, `in` |
| edges: target | 23 | `E` | `u1` .. `u8`: number of a node | `list`, `out`, `both` |
| edges: back | 26 | `E` | `u1` .. `u8`: numbers of edges, sorted by target | `both` |
| edges: directed | 27 | `E` | `u1`, 1 or 0 | with `D` = `"mixed"`, always |
| edges: order | 9 | `E` | `u1` .. `u8`, optional: the number the edge had where it came from | any |
| both: kind, key, fields | 17, 19, 0 | `V`, `E` | as in [Trees](#trees), optional | any |

The parts of the form are all there, and no others. Roles 20 and 21 stand under graphs and state machines only, 22 to 27 under nodes and edges only. All numbers count from 0 inside one graph. The edges of node `v` are `out[v - 1] .. out[v]`, `out[-1]` = 0; the same for `in`.

*Rules for every graph that is read,* with `n` nodes and `m` edges:
1. `out` and `in` never fall and end with `m`; without nodes there are no edges.
2. Sources and targets are below `n`. An edge without direction has source <= target; it is stored once.
3. Forms `out`, `both`: the edges stand by source, then target. Form `in`: by target, then source.
4. Form `both`: `back[in[v - 1] .. in[v]]` are exactly the edges with target `v`, rising.
5. Order holds 0 .. `m - 1`, each once.

*Verify* also checks that no key stands twice among the nodes, or among the edges, of one graph. Parallel edges and edges from a node to itself are allowed. A graph has less than 2^40 nodes and edges. A safe file holds no graphs.

*Value for people and JSON* (informative): `{"nodes": [{"kind": .., "id": .., fields ..}], "edges": [{"source": .., "target": .., "kind": .., "id": .., "directed": .., fields ..}], "directed": D}`. Source and target are ids when every node of the graph has one, else numbers from 0. Fields with these names: `$` as in [Trees](#trees). Reading this JSON back gives the same values: the types of fields are found from the values of the whole column, or given.

## State machines

Dtype `0xEF`. One row of the column is one machine: its *definition*. Machines that run, and their history, are ordinary tables. The column has element 0, rank 0 and no rows of its own; space `P`. Functions are names. **No reader, writer or tool calls them or runs anything a file holds.**

Children: *valid* (role 1, optional), and tables, each at most once: *states* (role 20) and *transitions* (role 21), always there; *events* (47), *functions* (48), *variables* (49), left out when no machine has any. A table has dtype `0xEC`, element 0, rank 0, no tail, no nulls, space `P`, and its own *ends* (role 2, `u8`) with a child space, in which its other columns stand. A null machine has no parts.

*Settings:* the tail is exactly `{"machine": 1, "unfit": "U", "failed": "G"}` with `U`, `G` = `ignore`, `error` or `fault`: what to do about an event that fits no transition, and about a function that failed. `fault`: go to the fault state.

A **reference** is `u1` .. `u8`: 0 is none, `k + 1` is number `k` of this machine. All other numbers count from 0 inside one machine. Structure columns have no tail, nulls or children.

| table | role | column |
|---|---|---|
| states | 19 key | the name |
| | 50 is | `u1`: 1 start + 2 end + 4 fault |
| | 24 out | `u1` .. `u8`: end of the transitions that leave this state |
| | 51 enter, 52 stay, 53 exit | references to functions, optional |
| | 0 | fields: the data of states with starting values, optional |
| transitions | 54 rule | `u1`: goes + 4 on + 16 reenter. Goes: 0 to its target, 1 to the previous state, 2 to the state the event names. On: 0 an event, 1 a value, 2 time, 3 nothing but its guard |
| | 23 target | reference to a state |
| | 55 event | reference to an event, optional |
| | 56 value | a column of any type, null where on is not 1, optional |
| | 57 after | `u1` .. `u8`: nanoseconds in the state, optional |
| | 58 guard, 59 action | references to functions, optional |
| | 60 priority | `u1` .. `u8`, optional: lower is tried first |
| | 9 order | the number the transition had where it came from, optional |
| | 0 | fields, optional |
| events | 19 key; 61 internal | the name; `u1`, 0 or 1 |
| | 62 about | the payload, JSON (`0xEA`), optional |
| functions | 19 key; 63 for | the name; `u1`: 0 guard, 1 action, 2 enter, 3 stay, 4 exit |
| variables | 19 key; 62 about | the name; the starting value, JSON, optional |

An optional column that is not there: none everywhere, or 0 everywhere. Names are texts (`0x90`) without nulls.

The transitions of state `k` are `out[k - 1] .. out[k]`, `out[-1]` = 0. Those behind the last `out` leave **any** state. They stand by source, then priority.

*Rules for every machine that is read:*
1. `is` < 8. Exactly one start, at most one fault; one if a setting says `fault`.
2. `out` never falls and stays within the transitions. No transition leaves an end state by its own number.
3. A reference points at something there, a function reference at a function for that use.
4. `rule` < 32, goes < 3. A target exactly when goes is 0, an event exactly when on is 0, a value exactly when on is 1, `after` > 0 exactly when on is 2. Goes 2 only when on is 0.
5. Priority never falls among the transitions of one source. Order holds each number once.

*Verify* also checks that no name stands twice in one table of one machine.

*Which transition* (informative): of those that leave the state, then of those that leave any state, the first whose on fits and whose guard says yes. In an end state: none. A state that is left and entered again runs exit and enter only with reenter. States no way leads to, and transitions behind one without a guard that always fits first, are allowed; a program may warn.

*Value for people and JSON* (informative): `{"states": [{"id": .., "start": true, "enter": .., fields ..}], "transitions": [{"source": .. or null, "target": .., "goes": .., "on": .., "event": .., "value": .., "after": .., "guard": .., "action": .., "reenter": true, "priority": .., fields ..}], "events": [{"id", "internal", "payload"}], "functions": [{"id", "for"}], "variables": [{"id", "start"}], "unfit": .., "failed": ..}`.

A safe file holds no state machines.

## From own ids to nodes and edges

A tree, or the *nodes* or *edges* of a graph, that has a *key* (role 19) may also have an index of the keys: *keys* (role 10), at most one, in the space `P` of its parent. Dtype `u8` (`0x53`), element 0, rank 0, no rows of its own, no nulls. Its tail has 18 bytes: a random seed (16), `bits` (0 to 47), `scope` (0 or 1). It has exactly three children, all with rank 0, dtype = element, no tail, no nulls, no children:

| Child | Role | Space | Element | Value |
|---|---|---|---|---|
| *ends* | 2 | `B`, child of `P`, with 2^bits rows | u8 | where the entries of each bucket end; the ends of `K` |
| *mark* | 3 | `K`, child of `B` | u1 | lowest byte of the hash |
| *row* | 3 | `K` | u4 or u8 | row of the node or edge in its own space, counted over all trees |

*Hash:* BLAKE2b with 8 bytes of output, the seed as its key, read as a little-endian u8, over: with scope 0 the byte `r` and the row of the tree or graph as u8; then, with both scopes, `s` and the UTF-8 of a text, or `i` and the number as i128. A key of type u8 is never negative there. The highest `bits` bits are the bucket.

Every node with a key has one entry, in its bucket; a node with a null key has none. *Verify* and the checker look at all of this. A reader that asks for one id must compare the key itself: the hash alone is never an answer. An entry that points outside of the rows is an error; one that points to another tree is passed over.

Scope 0 answers for one row, scope 1 also for all rows. Without an index that answers, the keys are read. State machines have no index: their names are found in the machine that was read.

*Writer* (informative). 4 to 7 entries in a bucket on average. Without being asked, an index is written where one tree or graph has more than 65,536 keys, and never with *optimize*: it takes about 3 bytes for each key, and below that size it hardly makes the first question faster. A changed table keeps the kind of index it has.

## Edges with any number of nodes

A graph column ([Graphs](#graphs)) whose tail is exactly `{"graph": 2, "form": "F", "directed": D, "hyper": true}`, with `F` = `list` or `in`. Its *edges* have no source, target, back and order, but exactly one table *members* (role 28): dtype `0xEC`, element 0, rank 0, no tail, no nulls, space `E`. Its *ends* (role 2, `u8`, one per edge) are the ends of a space `M`, child of `E`. One row of `M` is one node of one edge:

| child of | role | space | column | when |
|---|---|---|---|---|
| members: node | 29 | `M` | `u1` .. `u8`: number of a node | always |
| members: side | 30 | `M` | `u1`: 1 leaves (source), 2 arrives (target), 0 neither | `D` is not `false`, then always |
| members: back | 26 | `M` | `u1` .. `u8`: numbers of members | form `in` |
| nodes: in | 25 | `V` | `u1` .. `u8`: end of the members that are this node | form `in` |
| members: fields | 0 | `M` | any type | optional |

Role 28 stands under *edges* of a graph only, 29 and 30 under members only. *directed* (27) stands under *edges* with `D` = `"mixed"`, as in [Graphs](#graphs). Numbers in *back* and *in* count the members of one graph from 0.

*Rules for every graph that is read,* with `n` nodes and `t` members: the ends of the members never fall; every node is below `n`; a side is at most 2, and 0 in an edge without direction. With form `in`, `in` never falls and ends with `t`, and `back[in[v - 1] .. in[v]]` are exactly the members that are node `v`, rising. *Verify* also checks that every member is in an edge.

Edges and members keep the order in which they were given. An edge may have no member, one, two or more, and the same node more than once. The edges of node `v`: for each member in its part of *back*, the first edge whose end is greater.

*Value for people and JSON* (informative): an edge has `"members": [{"node": .., "side": "source" or "target", fields ..}]` in place of source and target (no side: neither), and the graph has `"hyper": true`. All graphs of a column have such edges or none; graphs without edges go with both.

---

[Back to the overview](README.md)
