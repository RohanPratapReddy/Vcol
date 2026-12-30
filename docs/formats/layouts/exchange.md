# Exchange with other programs

How trees, graphs and dumps of databases are read and written.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

This page is about conversions. It adds no rules for the bytes of a `.vcol` file.

## Trees and graphs in texts of other programs

Nothing of another format is ever stored: a text is read into the columns of [Trees](trees-and-graphs.md#trees), [Graphs](trees-and-graphs.md#graphs) and [Edges with any number of nodes](trees-and-graphs.md#edges-with-any-number-of-nodes), and written from them. This section says what stands where, so that other programs can make and read the same texts.

| Word | Files | Read | Written | Rows of the result |
|---|---|---|---|---|
| `graphml` | `.graphml` | yes | yes | one for each `<graph>` at the top |
| `node-link` | JSON | yes | yes | one for each object: alone, in one array, or one in a line |
| `mtx` | `.mtx` | yes | yes | one |
| `nested` | JSON | yes | yes | one for each value: alone or one in a line; an array is one tree with several roots |
| `newick` | `.nwk` `.newick` `.tree` | yes | yes | one for each tree |
| `nexus` | `.nex` `.nexus` `.nxs` | yes | yes | one for each tree of the blocks `trees` |
| `dot` | `.dot` `.gv` | no | yes | |
| `edges`, `nodes`, `parents` | tables (CSV) | yes, as tables | yes | one |
| `pickle`, `marshal`, `java`, `v8`, `gob`; `objects` | `.pkl` `.pickle`, `.pyc`, `.ser`, `.v8`, `.gob` | yes | no | one for each object |

*Result of reading:* a column `graph` or `tree`, and, when there is anything to say about the graph or tree as a whole, a column `about` with one JSON object for each row. Writing takes `about` back.

*Common rules:*

- gzip and zstd around a text are opened. Texts are UTF-8, with or without a mark at the start; GraphML may also be ISO-8859-1.
- Counts that a text states are compared, never allocated. Nothing is fetched and nothing is run.
- What has no place on the other side is reported, one line for each; with *strict* it is an error.
- Order: nodes, edges and members keep their order. The order of the fields is the order in which their names first appear. The order of members in a JSON object has no meaning.
- A null row, an empty tree in Newick and NEXUS, and more than one root there have no form and are errors.

### Marks for what a format does not have

GraphML and JSON carry it along under names of Vcol, which are ordinary data for other programs. Reading turns them back.

| What | Written as |
|---|---|
| an edge without direction in a graph of both kinds (JSON, Matrix Market) | two edges, one each way, with `vcol:directed` = false; the second also with `vcol:twin` = true, which reading leaves out |
| an edge with any number of nodes (JSON) | a node with `vcol:edge` = true, and one edge between it and each member. The edge goes from the marked node to a member on the side *target*, and from the member to the marked node otherwise; the side stands in `vcol:side` |
| its id, kind, direction | `vcol:edge:id`, `vcol:edge:kind`, `vcol:edge:directed` of the marked node |
| its field *x* | `vcol:edge.x` of the marked node |
| the id of a marked node | `vcol:edge:` and its number in the graph, when the other nodes have ids |

If an edge does not join exactly one marked and one unmarked node, all graphs stay as they are: marks and nodes remain as data, and this is reported.

### Node-link JSON

`{"directed": .., "multigraph": .., "vcol": {..}, "graph": {..}, "nodes": [..], "edges": [..]}`. `links` is read for `edges`. Without `directed` the graph has no direction, which is reported. In a node `id` and `kind`, in an edge `source`, `target` and `kind` have their meaning; every other member is a field. Members of the outer object that are not named here go to `about` as `file:` and their name.

`vcol` has only members that are true:

| Member | Meaning |
|---|---|
| `escaped` | a field with a name that has a meaning here has one `$` more in front of it |
| `numbered` | the nodes have no ids; what stands in `id` is their number |
| `edge ids` | `id` in an edge is its id, not a field |
| `mixed` | some edges have a direction and some do not |
| `hyper` | the edges join any number of nodes, also when there is none |

### GraphML

Fields are `<key>` with the types of GraphML. The namespace `urn:vcol` adds what is missing:

| Attribute | On | Meaning |
|---|---|---|
| `vcol:type` | `key` | the exact type: `i8` .. `u64`, `json`; `string`: a JSON text, for characters that XML cannot hold |
| `vcol:as` = `kind` | `key` | this is the kind, not a field |
| `vcol:ids` | `graph` | `number`: the ids are numbers; `none`: there are none, `n0`, `n1` .. are the numbers of the nodes |
| `vcol:edgeids` = `number` | `graph` | the ids of the edges are numbers |
| `vcol:prefix` | `graph` | stands before every id, because ids are unique in the whole file |
| `vcol:directed` | `graph`: `mixed`; `hyperedge`: `true`, `false` | direction where GraphML has no word for it |
| `vcol:hyper` | `graph` | the edges join any number of nodes; they are `<hyperedge>`, with the side in the `type` of each `<endpoint>`: `in` for *source*, `out` for *target* |

Graphs inside nodes: their nodes and edges stand beside the others, and the field `inside` names the node around them. A document type may only name itself: what it points to is not fetched, and one with definitions of its own is refused. No entity is known but the five of XML and numbers of characters.

### Matrix Market

An entry is an edge from its row to its column, and its value the field `weight`; *complex* gives `real` and `imag`, *pattern* no field. *symmetric*, *skew-symmetric* and *hermitian* give a graph without directions, with the smaller number first; the last two stand in `about` as `symmetry`. Comments stand there as `comment`. A matrix that is not square has nodes of the kinds `row` and `column`, all rows first. *array* is refused: such a matrix is no graph. An edge without direction gives one entry on or below the diagonal.

### Nested JSON, Newick, NEXUS

*Nested:* every node is an object, its children are the list `children`, the other members are fields.

*Newick, NEXUS:* the label of a node is the field `name`, the number after `:` is `length`, text in brackets is `comment`. In `about` stand `rooted` (`[&R]` before a tree is true, `[&U]` false), `comment`, and for NEXUS the `name` of the tree and `default` = true for the one with `*`. Other blocks and commands are left out and reported.

### Arrow (C data interface, streams, Parquet and Arrow files made from them)

`table/arrow.c`. A tree is `large_list<struct<..>>` with the extension name `vcol.tree`; a graph is `struct<nodes: large_list<struct<..>>, edges: large_list<struct<..>>>` with `vcol.graph`. Settings are JSON in `ARROW:extension:metadata`.

| Where | Child | Type | There when |
|---|---|---|---|
| node of a tree | `parent` | int64, -1 for a root | always |
| | `slot` | uint64 | the tree has places |
| node of a graph | `node` | int64, its number | the nodes have nothing else (Parquet has no empty structs); ignored on reading |
| edge | `source`, `target` | int64 | the edges have two ends |
| | `directed` | bool | the graph has both kinds of edges |
| | `members` | `large_list<struct<node: int64, side: text, ..>>` | the edges have any number of nodes |
| all but members | `kind`, `key` | as stored | they have one |
| all | fields | as stored | |

- Numbers of nodes count from 0 inside each tree or graph. `side` is `source`, `target` or null.
- A field called like one of these children gets `_` behind its name; its own name stands in its metadata.
- Metadata `vcol` of a field is JSON with what Arrow cannot say: `name`, `type` (`json`, `file`, `labels`, `char`, `datetime`, or the number of the array type), `shape`, `unit`, `ordered`, `levels`. A note that does not fit the values is ignored.
- The schema comes from all segments and changes of the column, without reading rows: every batch of a stream has the same one. A field that a segment does not have is null there.
- Arrays are `large_list` of all their numbers; `shape` has the one shape of all of them, or is empty. Not `fixed_size_list`: several versions of pyarrow (21 and 25 were seen) cannot carry nulls among them through Parquet. A reader takes both, and makes arrays of the one shape again when every list that is there has that many numbers. A field of arrays with several axes and different shapes, and vocabularies and other types without a form, make the whole column leave as JSON text.
- Reading takes 32 and 64 bit lists and whole numbers of any width, and refuses what the writer refuses: a number of a node that is not there, a null among sources, targets or `directed`, a null item, a list with a null in it.
- State machines leave as JSON text.

### Objects that other programs have dumped

`utils/graphs/pickle.c`. Python `pickle` (protocols 0 to 5) and `marshal`, Java `ObjectOutputStream`, `v8.serialize` of Node, Go `gob`. `objects` takes the one that its first bytes name without doubt (pickle from protocol 2, `.pyc`, Java, V8); the others have to be named.

**Every step is written down and none is done.** No module is imported, no class is looked for, nothing is called, for no name and with no option. Instructions of methods are left out; `about` says how many bytes. None of these formats is stored. Only an import that asks for it reads them: opening a file never does. Sizes are compared with the bytes that are there before memory is taken, values and references count against the limit of memory, and nothing goes deeper than 1,000 levels.

- Nodes: `kind` (`list`, `tuple`, `set`, `frozenset`, `dict`, `map`, `object`, `call`, `enum`, `code`, `outside`, `error`, `array`, `bytes`, `value`), `class` (a name), and as JSON `items`, `entries`, `fields`, `args`, `state`, `value`. Numbers of an array: `array` (type, `<f8`), `shape`, `order`, and the bytes in `data`. Node 0 is the whole.
- An object that is used once and holds only plain values stands inside of its user. Each other one is a node, with an edge to it: `kind` (`item`, `entry`, `key`, `field`, `arg`, `state`, `class`), `at` (its place there, from 0) and `name`. In the JSON a null stands at that place. So circles and shared objects stay.
- `entries` and `fields` are an object when all names are different texts, else a list of pairs. What JSON has no form for is an object with one name, as in [Code](code.md#code), and `date`, `time`, `datetime`, `timedelta`, `decimal`, `fraction`, `number` (type and value), `map`, `name`.
- `about`: `format`, `protocol`, `names`: all names of classes and functions in it, which the usual loader would have imported.
- Not read: Java objects in a form of their own (`Externalizable` of protocol 1), WebAssembly and shared memory of V8, formats that do not describe themselves (`bincode` and `postcard` of Rust, memory dumps of C), archives such as `.pt`.

## Dumps

| | read | written |
|---|---|---|
| PostgreSQL | SQL text of `pg_dump`, `pg_dumpall` | SQL text with `COPY` |
| MySQL, MariaDB | SQL text | SQL text |
| SQLite | `.dump` | SQL text |
| MongoDB | folder or `.bson` of `mongodump`, JSON of `mongoexport` | folder for `mongorestore` |
| Redis | append-only file without RDB preamble | commands for `redis-cli --pipe` |

Input may be gzip or zstd. An import reads the dump twice: first to find the types all values fit, then to store them. It is built beside the target and appears at once. A MongoDB collection has the columns `_id` (the Extended JSON of the value, as text) and `doc` (canonical Extended JSON without `_id`); Redis has one table `keys` per numbered database with `key`, `type`, `expires`, `value`. What changed or was left out is in `<file>.import/report.json`, statements in `other.sql`; none is ever run.

---

[Back to the overview](README.md)
