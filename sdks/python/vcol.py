"""Thin Python wrapper over the compiled `_vcol` C extension (pyport.c + vcol.c)."""
import atexit
import concurrent.futures
import contextlib
import io
import json
import os
import threading
import types
import warnings

try:
    from . import _vcol
except ImportError:
    import _vcol  # type: ignore

VcolError = _vcol.VcolError
Table = _vcol.Table
Db = _vcol.Db                      # a file with many databases and tables
db_init, db_is, db_backup, db_import, db_export = _vcol.db_init, _vcol.db_is, _vcol.db_backup, _vcol.db_import, _vcol.db_export
VCOL_HDR_MAGIC = _vcol.VCOL_HDR_MAGIC
VCOL_HDR_VERSION = _vcol.VCOL_HDR_VERSION

# Input kind constants
W5I_NUMBERS = _vcol.W5I_NUMBERS
W5I_DATETIME = _vcol.W5I_DATETIME
W5I_TEXT = _vcol.W5I_TEXT
W5I_CHAR = _vcol.W5I_CHAR
W5I_DECIMAL = _vcol.W5I_DECIMAL
W5I_LABELS = _vcol.W5I_LABELS
W5I_DOCS = _vcol.W5I_DOCS
W5I_TABLE = _vcol.W5I_TABLE
W5I_ARRAY = _vcol.W5I_ARRAY
W5I_FILES = _vcol.W5I_FILES
W5I_CLIPS = _vcol.W5I_CLIPS
W5I_URL = _vcol.W5I_URL
W5I_EMAIL = _vcol.W5I_EMAIL
W5I_PHONE = _vcol.W5I_PHONE
W5I_STRUCT = _vcol.W5I_STRUCT
W5I_COMPLEX = _vcol.W5I_COMPLEX
W5I_FRACTION = _vcol.W5I_FRACTION
W5I_BYTES = _vcol.W5I_BYTES
W5I_ENUM = _vcol.W5I_ENUM

# Value kind constants
W5V_NUMBERS = _vcol.W5V_NUMBERS
W5V_DATETIME = _vcol.W5V_DATETIME
W5V_DECIMAL = _vcol.W5V_DECIMAL
W5V_CHAR = _vcol.W5V_CHAR
W5V_LABELS = _vcol.W5V_LABELS
W5V_BYTES = _vcol.W5V_BYTES
W5V_ARRAY = _vcol.W5V_ARRAY
W5V_CLIPS = _vcol.W5V_CLIPS

# Type code constants
W5T_TEXT = _vcol.W5T_TEXT
W5T_JSON = _vcol.W5T_JSON
W5T_YAML = _vcol.W5T_YAML
W5T_AV = _vcol.W5T_AV
W5T_TABLE = _vcol.W5T_TABLE
W5T_DECIMAL = _vcol.W5T_DECIMAL
W5T_BYTE = _vcol.W5T_BYTE
W5T_BYTES = _vcol.W5T_BYTES
W5T_STRUCT = _vcol.W5T_STRUCT
W5T_ENUM = _vcol.W5T_ENUM


class ArrowColumns:
    """Holds one export for one consumer (the Arrow PyCapsule interface)."""
    def __init__(self, capsules):
        self._capsules = capsules

    def __arrow_c_array__(self, requested_schema=None):
        return self._capsules


class ArrowBatches:
    """Batches of rows for one consumer after another (the Arrow PyCapsule stream interface)."""
    def __init__(self, args, paths):
        self._args, self._paths = args, paths

    def __arrow_c_stream__(self, requested_schema=None):
        return _vcol.arrow_stream(*self._args, paths=self._paths)


class _ValueReader(io.RawIOBase):
    def __init__(self, blob):
        self._b = blob

    def readable(self):
        return True

    def seekable(self):
        return True

    def readinto(self, buf):
        return self._b.readinto(buf)

    def tell(self):
        return self._b.tell()

    def seek(self, at, whence=0):
        at += (0, self._b.tell(), self._b.size())[whence]
        if at < 0:
            raise ValueError("negative seek position")
        return self._b.seek(at)

    def close(self):
        if not self.closed:
            self._b.close()
        super().close()


class VColWriter(_vcol.Writer):
    """write(columns, rows=None), write_arrow(table), write_scan(scan), write_from(...), flush(), finish(), abort()."""
    __slots__ = ()

    def write_from(self, columns, sources, row=None, chunk=1 << 20):
        """One row whose long values come from open binary files or iterables of bytes: sources = {column: source}.
        columns holds the row with empty values in these columns."""
        self.begin(columns, row)
        for col, src in sources.items():
            for piece in iter(lambda: src.read(chunk), b"") if hasattr(src, "read") else src:
                self.more(col, piece)
        self.end()


def _warn(notes):
    for n in notes:
        warnings.warn(n, stacklevel=3)


def _format_of(name):
    ends = {"graphml": "graphml", "mtx": "mtx", "nwk": "newick", "newick": "newick", "tree": "newick", "nex": "nexus", "nexus": "nexus", "nxs": "nexus", "pkl": "pickle", "pickle": "pickle", "pyc": "marshal", "ser": "java", "v8": "v8", "gob": "gob"}
    parts = name.lower().split(".")
    if len(parts) > 1 and parts[-1] in ("gz", "zst"):
        parts.pop()
    if len(parts) < 2 or parts[-1] not in ends:
        raise ValueError("%s: its name does not say the format" % name)
    return ends[parts[-1]]


def _escaped(attributes, taken, means=("kind",)):
    """An attribute with a name that means something gets a $ before it, as Vcol does it. means: these names have that meaning on purpose, when their values allow it."""
    out = {}
    for k, v in attributes.items():
        if not isinstance(k, str):
            raise TypeError("the name of an attribute is a text, not %r" % (k,))
        out["$" + k if k.lstrip("$") in taken or (k[:1] == "$" and k.lstrip("$") in means) else k] = v
    return out


def _node_link(g):
    about = dict(g.graph)
    own = dict(about.pop("vcol", None) or {}, escaped=True)
    edges, means = [], ("kind", "id") if own.get("edge ids") else ("kind",)
    for e in g.edges(keys=True, data=True) if g.is_multigraph() else g.edges(data=True):
        x = _escaped(e[-1], ("source", "target"), means)
        if g.is_multigraph():
            x["key"] = e[2]
        edges.append(dict(x, source=e[0], target=e[1]))
    return {"directed": g.is_directed(), "multigraph": g.is_multigraph(), "vcol": own, "graph": about, "nodes": [dict(_escaped(a, ("id",)), id=n) for n, a in g.nodes(data=True)], "edges": edges}


def _of_node_link(networkx, d):
    own = d.get("vcol") or {}
    many = d["multigraph"]
    g = getattr(networkx, ("Multi" if many else "") + ("DiGraph" if d["directed"] else "Graph"))()
    g.graph.update(d["graph"])
    kept = {k: v for k, v in own.items() if k not in ("escaped", "numbered")}
    if kept:
        g.graph["vcol"] = kept

    def rest(x, taken):
        return {k[1:] if own.get("escaped") and k[:1] == "$" and k.lstrip("$") in taken and x.get(k[1:]) is None else k: v for k, v in x.items() if v is not None}

    for x in d["nodes"]:
        n = x.pop("id")
        g.add_node(n, **rest(x, ("id", "kind")))
    for x in d["edges"]:
        s, t = x.pop("source"), x.pop("target")
        if many:
            g.add_edge(s, t, x.pop("key", None), **rest(x, ("source", "target", "kind", "id")))
        else:
            g.add_edge(s, t, **rest(x, ("source", "target", "kind", "id")))
    return g


# ---- PyTorch Geometric. Written after its version 2.8.1: data/data.py, data/hetero_data.py, data/storage.py
def _pyg_no(where, why):
    raise ValueError("PyTorch Geometric: %s %s" % (where, why))


def _pyg_type(name):
    """The name of a node type, or of an edge type in the way PyTorch Geometric writes it as one word."""
    parts = name if isinstance(name, tuple) else (name,)
    if len(parts) not in (1, 3) or not all(isinstance(p, str) and p and "__" not in p and (len(parts) == 1 or (p[0] != "_" and p[-1] != "_")) for p in parts):
        _pyg_no("the type %r" % (name,), "is not a text without __ in it, or three of them")
    return "__".join(parts)


class _PygFields:
    """The fields of all nodes or all edges, collected type by type and graph by graph."""

    def __init__(self):
        self.n, self.f = 0, {}

    def add(self, name, at, value):
        kind = ("text",) if isinstance(value, list) else (value.dtype.kind, value.dtype.itemsize) + value.shape[1:]
        if self.f.setdefault(name, (kind, []))[0] != kind:
            _pyg_no(name, "has not the same type and shape everywhere: %r and %r" % (self.f[name][0], kind))
        self.f[name][1].append((at, value))

    def columns(self, np):
        return {name: _pyg_column(np, kind, parts, self.n) for name, (kind, parts) in self.f.items()}


def _pyg_column(np, kind, parts, n):
    """n rows, null where no part is."""
    if kind == ("text",):
        out = [None] * n
        for at, v in parts:
            out[at:at + len(v)] = v
        return {"kind": "text", "values": out}
    if len(parts) == 1 and len(parts[0][1]) == n:
        v, valid = parts[0][1], None
    else:
        v, valid = np.zeros((n,) + kind[2:], parts[0][1].dtype), np.zeros(n, bool)
        for at, p in parts:
            v[at:at + len(p)], valid[at:at + len(p)] = p, True
    v = np.ascontiguousarray(v)
    spec = {} if valid is None or valid.all() else {"valid": valid}
    if len(kind) == 2 and kind != ("f", 2):
        return dict(spec, kind="bool" if kind[0] == "b" else "%s%d" % (kind[0], 8 * kind[1]), values=v)
    shape = list(kind[2:]) or [1]
    return dict(spec, kind={1: "vector", 2: "matrix"}.get(len(shape), "tensor"), element="%s%d" % ({"b": "u"}.get(kind[0], kind[0]), 8 * kind[1]), shape=shape, values=v)


def _pyg_in(graphs):
    import numpy as np
    import torch
    from torch_geometric.data import Data, HeteroData
    if not graphs:
        raise ValueError("an empty list of graphs")
    hetero = type(graphs[0]) is HeteroData
    nodes, edges, rows, about = _PygFields(), _PygFields(), {}, []
    kinds, levels, ends, sources, targets, ways = ([], []), ({}, {}), ([], []), [], [], []

    def array(where, v):
        try:
            a = v.detach().cpu().numpy() if isinstance(v, torch.Tensor) else v
        except (TypeError, RuntimeError) as e:
            _pyg_no(where, "cannot be stored: %s" % e)
        if a.dtype.kind not in "biuf" or a.dtype.itemsize > 8:
            _pyg_no(where, "has the type %s, which has no place" % a.dtype)
        return a.astype(a.dtype.newbyteorder("="), copy=False)

    def stores_of(data):
        return [(None, data.stores[0])] + (data.node_items() + data.edge_items() if hetero else [])

    def place(data, of, store, key, v, a):
        """"node", "edge" or "row": what PyTorch Geometric takes this tensor for."""
        if a.ndim and data.__cat_dim__(key, v, store) == 0:
            if not isinstance(of, tuple) and (of is not None or not hetero) and store.is_node_attr(key):
                return "node"
            if (isinstance(of, tuple) or not hetero) and "edge_index" in store and store["edge_index"].shape[-1] and store.is_edge_attr(key):
                return "edge"
        return "row"

    # y of the shape [1, 3] belongs to the graph, but in a graph with one node it looks like one of the node: what is not the same everywhere belongs to the graphs
    seen = {}
    for data in graphs if len(graphs) > 1 else ():
        for of, store in stores_of(data) if (type(data) is HeteroData) == hetero else ():
            for key, v in store.items():
                if type(v) in (torch.Tensor, np.ndarray) and v.ndim and 0 not in v.shape:
                    seen.setdefault((of, key), set()).add((place(data, of, store, key, v, v), str(v.dtype), tuple(v.shape[1:])))

    for r, data in enumerate(graphs):
        if type(data) not in (Data, HeteroData) or (type(data) is HeteroData) != hetero:
            _pyg_no("graph %d" % r, "is a %s; all are Data, or all are HeteroData" % type(data).__name__)
        first, stores = nodes.n, []
        parts = stores_of(data)
        begin = {}                                                      # node type -> its first node in this graph, and how many
        for of, store in parts if hetero else [(None, data)]:
            if hetero and (of is None or isinstance(of, tuple)):
                continue
            n = store.num_nodes
            if n is None:
                if hetero or data.keys():
                    _pyg_no("graph %d" % r, "does not say how many nodes it has%s: set num_nodes" % (" of the type %r" % of if hetero else ""))
                n = 0
            begin[of] = nodes.n, int(n)
            if hetero:
                kinds[0].append(np.full(n, levels[0].setdefault(_pyg_type(of), len(levels[0])), "u4"))
            nodes.n += int(n)
        for of, store in parts:
            is_edge, word = isinstance(of, tuple) or not hetero, None if of is None else _pyg_type(of)
            dot = "" if of is None else word + "."
            m, keep, held, mine = 0, None, [], {}
            if is_edge and "edge_index" in store:
                v = store["edge_index"]
                if type(v) not in (torch.Tensor, np.ndarray) or v.ndim != 2 or v.shape[0] != 2 or array("edge_index", v).dtype.kind not in "iu":
                    _pyg_no(dot + "edge_index", "is not a tensor of whole numbers with the shape [2, edges]")
                e = array("edge_index", v).astype("i8")
                m = e.shape[1]
            for key, v in store.items():
                where, how = dot + key, {"key": key}
                held.append(how)
                if type(v) in (torch.Tensor, np.ndarray):
                    a = array(where, v)
                    how["type"] = str(v.dtype) if type(v) is torch.Tensor else "numpy." + v.dtype.name
                    if a.ndim == 1 and a.dtype == "f2":
                        how["flat"] = True                              # half floats are only stored in arrays
                    at = place(data, of, store, key, v, a) if len(seen.get((of, key), ())) < 2 else "row"
                    if key == "edge_index" and is_edge:
                        how["in"] = "edges"
                    elif not a.size or a.ndim > 8:
                        if a.ndim > 8:
                            _pyg_no(where, "has more than 8 axes")
                        how.update({"in": "empty", "shape": list(a.shape)})
                    elif at == "node":
                        how["in"] = "node"
                        nodes.add(where, begin[of][0], a)
                    elif at == "edge":
                        how["in"] = "edge"
                        mine[where] = a
                    else:
                        how["in"] = "row"
                        if not a.ndim:
                            how["single"] = True
                            a = a.reshape(1)
                        if where in ("graph", "about"):
                            _pyg_no(where, "is the name of a column that the graph itself needs")
                        rows.setdefault(where, {})[r] = a
                elif isinstance(v, list) and v and all(isinstance(t, str) for t in v) and (len(v) == begin[of][1] if of in begin else False):
                    how["in"] = "node"
                    nodes.add(where, begin[of][0], v)
                elif isinstance(v, list) and m and len(v) == m and all(isinstance(t, str) for t in v):
                    how["in"] = "edge"
                    mine[where] = v
                else:
                    try:
                        same = repr(json.loads(json.dumps(v, allow_nan=False))) == repr(v)
                    except (TypeError, ValueError):
                        same = False
                    if not same:
                        _pyg_no(where, "is a %s that has no place" % type(v).__name__)
                    how.update({"in": "value", "value": v})
            if m:
                a, b = (begin.get(of[0]), begin.get(of[2])) if hetero else (begin[None],) * 2
                if a is None or b is None:
                    _pyg_no(word, "joins a type of nodes that the graph does not have")
                for q, x in (a, 0), (b, 1):
                    if e[x].min() < 0 or e[x].max() >= q[1]:
                        _pyg_no(dot + "edge_index", "names a node that is not there")
                if a == b:
                    f = _PygFields()
                    f.n = m
                    for k, v in mine.items():
                        f.add(k, 0, v)
                    keep = _vcol.edges_once({"source": np.ascontiguousarray(e[0]), "target": np.ascontiguousarray(e[1]), "edges": f.columns(np)}, a[1])
                if keep is not None:
                    keep = np.asarray(keep)
                    e = e[:, keep]
                    mine = {k: [t for t, y in zip(v, keep) if y] if isinstance(v, list) else v[keep] for k, v in mine.items()}
                m = e.shape[1]
                for k, v in mine.items():
                    edges.add(k, edges.n, v)
                sources.append(e[0] + (a[0] - first))
                targets.append(e[1] + (b[0] - first))
                ways.append(np.full(m, keep is None))
                if hetero:
                    kinds[1].append(np.full(m, levels[1].setdefault(word, len(levels[1])), "u4"))
                edges.n += m
            stores.append({"of": of if of is None else list(of) if isinstance(of, tuple) else of, "keys": held})
        ends[0].append(nodes.n)
        ends[1].append(edges.n)
        about.append(json.dumps({"pyg": {"class": type(data).__name__, "stores": stores}}))
    for x, names in (0, nodes.f), (1, edges.f):
        for name, (_, parts) in names.items() if hetero else ():        # paper.x may not be the field of two types
            if sum(name.startswith(t + ".") for t in levels[x]) > 1:
                _pyg_no(name, "could belong to two types")
    join = lambda x, t: np.concatenate(x).astype(t, copy=False) if x else np.zeros(0, t)
    way = join(ways, bool)
    spec = {"kind": "graph", "node_ends": ends[0], "edge_ends": ends[1], "source": join(sources, "i8"), "target": join(targets, "i8"),
            "directed": bool(way[0]) if len(way) and (way == way[0]).all() else way if len(way) else True, "nodes": nodes.columns(np), "edges": edges.columns(np)}
    for x, key in (0, "node_kind"), (1, "edge_kind"):
        if levels[x] and kinds[x]:
            spec[key] = {"kind": "labels", "levels": list(levels[x]), "values": join(kinds[x], "u4").tolist()}
    out = {"graph": spec, "about": {"kind": "json", "values": about}}
    for name, of in rows.items():
        have = list(of.values())
        if any(a.dtype != have[0].dtype or a.ndim != have[0].ndim for a in have):
            _pyg_no(name, "has not the same type everywhere")
        a, shapes = have[0], np.zeros((len(graphs), have[0].ndim), "u4")
        for r, v in of.items():
            shapes[r] = v.shape
        out[name] = {"kind": {1: "vector", 2: "matrix"}.get(a.ndim, "tensor"), "element": "%s%d" % ({"b": "u"}.get(a.dtype.kind, a.dtype.kind), 8 * a.dtype.itemsize), "ndim": a.ndim, "shapes": shapes,
                     "values": np.concatenate([v.reshape(-1) for v in have]), "valid": np.array([r in of for r in range(len(graphs))])}
    return out


def _pyg_out(a, about, read):
    import numpy as np
    import torch
    from torch_geometric.data import Data, HeteroData
    source, target = np.asarray(a["source"]), np.asarray(a["target"])
    ends = [np.concatenate([[0], np.asarray(a[k])]).astype("i8") for k in ("node_ends", "edge_ends")]
    way = a["directed"] if isinstance(a["directed"], bool) else np.asarray(a["directed"])
    codes = [np.asarray(a[k]["values"]) if k in a else None for k in ("node_kind", "edge_kind")]

    def field(f, at):
        """Rows at of a field: an array, or a list where it is none or has nulls."""
        if isinstance(f, list):
            return [f[i] for i in at]
        if f["kind"] in ("labels", "json"):
            v = [f["values"][i] for i in at]
            return [None if x is None else f["levels"][x] if f["kind"] == "labels" else json.loads(x) for x in v]
        v = np.asarray(f["values"])
        if "element" in f:
            if "shape" not in f:
                k, size, begin, out = np.asarray(f["shapes"]).reshape(-1, f["ndim"]).astype("i8"), int(f["element"][1:]) // 8, 0, []
                bytes_ = k.prod(axis=1) * size
                begin = np.cumsum(bytes_) - bytes_
                ok = f.get("valid")
                return [None if ok is not None and not ok[i] else v[begin[i]:begin[i] + bytes_[i]].copy().view(f["element"][0] + str(size)).reshape(k[i]) for i in at]
            v = np.frombuffer(f["values"], f["element"][0] + str(int(f["element"][1:]) // 8)).reshape([-1] + f["shape"])
        v = v[at]
        ok = np.asarray(f["valid"])[at] if "valid" in f else None
        return v if ok is None or ok.all() else [x if y else None for x, y in zip(v if v.ndim > 1 else v.tolist(), ok)]

    def edges_of(at, nodes, local):
        s, t = local[source[at]], local[target[at]]
        one = way if isinstance(way, bool) else way[at]
        if one is True or (one is not False and one.all()):
            return s, t, at
        s, t, e = _vcol.edges_twice({"source": s, "target": t, "directed": None if one is False else one}, nodes)
        return np.asarray(s), np.asarray(t), at[np.asarray(e)]

    def typed(v, how, where):
        if isinstance(v, list):
            if "type" in how:
                _pyg_no(where, "has nulls now")
            return v
        if how["type"].startswith("numpy."):
            return np.array(v, how["type"][6:])
        return torch.from_numpy(np.array(v)).to(getattr(torch, how["type"].split(".")[1]))

    out = []
    for r in range(len(ends[0]) - 1):
        n0, n1, e0, e1 = (int(x) for x in (ends[0][r], ends[0][r + 1], ends[1][r], ends[1][r + 1]))
        note = json.loads(about[r]) if about is not None and isinstance(about[r], str) else about[r] if about is not None else None
        pyg = note.get("pyg") if isinstance(note, dict) else None
        if not pyg:
            local = np.arange(n1 - n0)
            s, t, at = edges_of(np.arange(e0, e1), n1 - n0, local)
            tensor = lambda v: v if isinstance(v, list) else torch.from_numpy(np.array(v))
            data = Data(edge_index=torch.from_numpy(np.array([s, t])), num_nodes=n1 - n0)
            for key, rows, group in ("node", np.arange(n0, n1), "nodes"), ("edge", at, "edges"):
                for name, f in a[group].items():
                    data[name if key == "node" or name.startswith("edge") else "edge_" + name] = tensor(field(f, rows))
                if key + "_key" in a:
                    data[key + "_key"] = tensor(field(a[key + "_key"], rows))
                k = a.get(key + "_kind")
                if k:
                    codes_ = field(dict(k, kind="u32"), rows)
                    data[key + "_type"] = codes_ if isinstance(codes_, list) else torch.from_numpy(codes_.astype("i8"))
                    data[key + "_type_names"] = list(k["levels"])
            if note:
                data["about"] = note
            out.append(data)
            continue
        hetero = pyg["class"] == "HeteroData"
        data = HeteroData() if hetero else Data()
        where = {None: np.arange(n0, n1)}
        for store in pyg["stores"]:
            of = tuple(store["of"]) if isinstance(store["of"], list) else store["of"]
            word = None if of is None else _pyg_type(of)
            dot, x = "" if of is None else word + ".", int(isinstance(of, tuple))
            to = data if of is None else data[of]
            if of is None and hetero:
                at = nodes = None
            else:
                rows = np.arange(*((n0, n1), (e0, e1))[x])
                if hetero:
                    names = a[("node_kind", "edge_kind")[x]]["levels"] if codes[x] is not None else []
                    rows = rows[codes[x][rows] == names.index(word)] if word in names else rows[:0]
                if not x:
                    where[of] = nodes = rows
                if x or not hetero:
                    local = np.full(n1 - n0, -1)
                    if hetero:
                        local[where[of[2]] - n0] = np.arange(len(where[of[2]]))
                        t = local[target[rows]]
                        local[:] = -1
                        local[where[of[0]] - n0] = np.arange(len(where[of[0]]))
                        if of[0] == of[2]:
                            s, t, at = edges_of(rows, len(where[of[0]]), local)
                        else:
                            s, at = local[source[rows]], rows
                    else:
                        local[:] = np.arange(n1 - n0)
                        s, t, at = edges_of(np.arange(e0, e1), n1 - n0, local)
            for how in store["keys"]:
                key, place, name = how["key"], how["in"], dot + how["key"]
                if place == "value":
                    v = how["value"]
                elif place == "empty":
                    v = typed(np.zeros(how["shape"]), how, name)
                elif place == "edges":
                    v = typed(np.array([s, t]), how, name)
                elif place == "row":
                    v = read(name)
                    if v is None or v[r] is None:
                        _pyg_no(name, "is not in the file any more")
                    kind = np.dtype(how["type"].split(".")[1])
                    v = np.frombuffer(v[r][1], "u1" if kind == bool else kind).reshape(v[r][0])
                    v = typed(v.reshape(()) if how.get("single") else v, how, name)
                else:
                    f = a[place + "s"].get(name)
                    if f is None:
                        _pyg_no(name, "is not in the file any more")
                    v = field(f, nodes if place == "node" else at)
                    if how.get("flat") and not isinstance(v, list):
                        v = v[:, 0]
                    v = typed(v, how, name)
                to[key] = v
        out.append(data)
    return out


class VColio:
    """Direct 1-call Python facade over the `_vcol` C library."""

    __slots__ = ("_path", "_profile", "_table", "signed_by", "signed", "sealed_by")

    def __init__(self, path=None, profile=2):
        self.signed_by = None
        self.sealed_by = None
        self.signed = {}
        self._path = path
        self._profile = profile
        self._table = None

    def _require_path(self):
        if self._path is None:
            raise ValueError("VColio path is not set")
        return self._path

    def _ensure_open(self):
        if self._table is None:
            self._table = _vcol.open(self._require_path(), self._profile)
        return self._table

    # ---- lifecycle
    def open(self, path=None, profile=None):
        if path is not None:
            self._path = path
        if profile is not None:
            self._profile = profile
        if self._table is not None:
            self._table.close()
        self._table = _vcol.open(self._require_path(), self._profile)
        return self

    def close(self):
        if self._table is not None:
            self._table.close()
            self._table = None

    def __enter__(self):
        self._ensure_open()
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
        return False

    @property
    def later(self):
        """Every method as a task on the threads of the library: await table.later.append(df). See submit()."""
        return _Later(self)

    def __len__(self):
        return len(self._ensure_open())

    @property
    def path(self):
        return self._path

    @property
    def rows(self):
        return self._ensure_open().rows

    @property
    def ncols(self):
        return self._ensure_open().ncols

    # ---- reader / parser
    def columns(self):
        return self._ensure_open().columns()

    def schema(self):
        return self._ensure_open().schema()

    def forms(self):
        """{column: dict}: what the types of structs ("fields", "called"), enums ("names", "numbers", "withdrawn"), bytes ("size"), complex numbers and fractions ("of") consist of."""
        return {k: json.loads(v) for k, v in self._ensure_open().forms().items()}

    @property
    def permissions(self):
        """What may be done with the file: letters such as "rwac-uvp". vcol.set_permissions changes it."""
        return permissions(self._require_path())["permissions"]

    def read_column(self, col, start=0, count=None):
        return self._ensure_open().read_column(col, start, count)

    def read_columns(self, cols=None, start=0, count=None, threads=0):
        return self._ensure_open().read_columns(cols, start, count, threads)

    def read_ranges(self, ranges, cols=None, threads=0):
        """Many (start, count) ranges of rows in one call: a list per column, the ranges one after another."""
        return self._ensure_open().read_ranges(ranges, cols, threads)

    def find_many(self, col, keys):
        """The rows of many keys in one pass over the column: a list of row numbers per key."""
        return self._ensure_open().find_many(col, keys)

    def read_dict(self, cols=None, start=0, count=None, threads=0):
        return self._ensure_open().read_dict(cols, start, count, threads)

    def find(self, col, low, high=None):
        """The numbers of the rows with this value, or with one from low to high. A value may be given as it is or as text."""
        return self._ensure_open().find(col, low, high)

    def doc_find(self, col, path, low, high=None):
        return self._ensure_open().doc_find(col, path, low, high)

    def url_find_domain(self, col, domain, suffix=None):
        return self._ensure_open().url_find_domain(col, domain, suffix)

    def phone_find_cc(self, col, calling_code):
        return self._ensure_open().phone_find_cc(col, calling_code)

    def field(self, col, row, path):
        return self._ensure_open().field(col, row, path)

    def fields(self, col):
        return self._ensure_open().fields(col)

    def raw_yaml(self, col, row):
        return self._ensure_open().raw_yaml(col, row)

    def find_node(self, col, row, id, edges=False):
        """The number of the node (edges=True: the edge) of one tree or graph that has this id, or None. Numbers count from 0, as
        the file keeps the nodes and edges of the row."""
        return self._ensure_open().find_node(col, row, id, edges)

    def find_nodes(self, col, id, edges=False):
        """All nodes (edges=True: edges) with this id in all rows: [(row, number)]."""
        return self._ensure_open().find_nodes(col, id, edges)

    def row_of(self, col, key, as_int=False):
        return self._ensure_open().row_of(col, key, as_int)

    def history(self):
        return self._ensure_open().history()

    def inspect(self, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.inspect(self._require_path(), prof)

    def dump(self, out_path, columns=None, where=None, format="csv", limit=-1, row_id=False, escape=False):
        return _vcol.dump(self._require_path(), out_path, columns, where, format, limit, row_id, escape)

    def advise(self):
        return _vcol.advise(self._require_path())

    def verify_file(self):
        return _vcol.verify_file(self._require_path())

    def verify(self):
        self.close()
        _vcol.verify_file(self._require_path())
        return True

    # ---- creator / writer / save / load
    @classmethod
    def create(cls, path, columns, **options):
        """Writes a new file. columns: {name: list, or {"kind": .., "values": ..}}.

        Trees, graphs and state machines ("tree", "graph", "machine") take dicts or JSON texts of the shape in which they are read:
          tree     {"id": .., "kind": .., fields .., "children": [..]}
          graph    {"nodes": [{"id": .., fields ..}], "edges": [{"source": id, "target": id, fields ..}], "directed": True}
          machine  {"states": [{"id": .., "start": True}], "transitions": [{"source": .., "target": .., "event": .., "guard": ..}]}
        with "types": {field: "i8" .. "u64", "f32", "f64", "bool", "text" or "json"} where the values do not say it. Trees and graphs also as arrays for all rows
        together: "ends" with "parent" or "depth"; "node_ends", "edge_ends" with "source", "target" or "start", "other"; and "nodes", "edges": {field: column}.
        Edges with any number of nodes: {.., "edges": [{"members": [{"node": id, "side": "source" or "target" or left out, fields ..}], fields ..}], "hyper": True}, or as arrays
        "member_ends" (one per edge), "member", "side" (0 none, 1 source, 2 target) and "members": {field: column}. All graphs of a column have such edges or none.
        Names of functions in state machines are only names: nothing calls them.
        Values with parts:
          struct    dicts. The types come from the values, or from "fields": {"x": "f8", "y": "f4"} (names as in schema()); "called": the name of the type. Or a column for each field:
                    {"kind": "struct", "fields": {"x": [..], "y": {"kind": "f32", "values": [..]}}}
          enum      "names": the names there may be, or a class of the module enum; "numbers", "withdrawn". Other names are refused, also later, except with new_names=True
          bytes     "size" when every row has as many
          complex   Python's or numpy's; "of": "f4" or "f8". Arrays of them: "re" and "im", two columns of vectors, matrices or tensors
          fraction  fractions.Fraction, or texts like "1/3"
        "place.x", "z.re", "price.num" are the parts, wherever a column is read, searched or changed.

        permissions: what may be done with the new file, such as "readonly", "append-only" or "rwac"; versions_inside=False: it never keeps versions of its own.

        Methods of classes ("code") are what vcol.code_of(a function or a class) gives, or JSON as they are read. They are words that say
        what a method does; Vcol has nothing that could run them.

        "index" of a tree, "node_index" and "edge_index" of a graph: an index from ids to nodes and edges, for find_node and
        find_nodes. True: for questions about one row; "all": also about all rows; False: none; "auto" (default): where one
        row has more than 65,536 ids, but not with optimize.

        sharing: equal stretches of values inside trees, graphs and state machines. True (default): stored once
        where the file gets smaller; False: never; "always": wherever there are any.
        """
        _vcol.write(path, columns, options or None)
        return cls(path)

    def write(self, columns, **options):
        self.close()
        _vcol.write(self._require_path(), columns, options or None)
        return self

    def save(self, path=None, columns=None, **options):
        target = path if path is not None else self._require_path()
        self.close()
        if columns is not None:
            _vcol.save(target, columns, options or None)
        elif self._path is not None and target != self._path:
            _vcol.copy_to(self._path, target, options or None)
        else:
            _vcol.compact(self._require_path(), options or None)
        self._path = target
        return self

    def load(self, cols=None, start=0, count=None, threads=0, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.load(self._require_path(), cols, start, count, threads, prof)

    def read_vcol(self, columns=None, lookup=None, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.read_vcol(self._require_path(), columns, lookup, prof)

    def to_duckdb(self, connection=None, lookup=None, columns=None):
        duckdb = _imp_duckdb()
        con = connection if connection is not None else duckdb.default_connection()
        data = self.read_vcol(columns=columns, lookup=lookup)
        _register_vcol_data(con, "vcol", data)
        return con.sql("SELECT * FROM vcol")

    def query(self, sql, lookup=None, connection=None, columns=None):
        duckdb = _imp_duckdb()
        con = connection if connection is not None else duckdb.default_connection()
        data = self.read_vcol(columns=columns, lookup=lookup)
        _register_vcol_data(con, "vcol", data)
        return con.sql(sql)

    @staticmethod
    def load_file(path, cols=None, start=0, count=None, threads=0, profile=2):
        return _vcol.load(path, cols, start, count, threads, profile)

    # ---- appender / updater / deleter / compactor
    def append(self, columns, **options):
        self.close()
        return _vcol.append(self._require_path(), columns, options or None)

    def append_file(self, src, from_fmt=None, **options):
        self.close()
        return _vcol.append_file(self._require_path(), src, from_fmt, options or None)

    def append_columns(self, columns, **options):
        self.close()
        return _vcol.append_columns(self._require_path(), columns, options or None)

    def append_columns_file(self, src, from_fmt=None, **options):
        self.close()
        return _vcol.append_columns_file(self._require_path(), src, from_fmt, options or None)

    def update(self, start, columns, **options):
        self.close()
        return _vcol.update(self._require_path(), start, columns, options or None)

    def update_file(self, start, src, from_fmt=None, **options):
        self.close()
        _vcol.update_file(self._require_path(), start, src, from_fmt, options or None)

    def delete(self, start, count, **options):
        self.close()
        return _vcol.delete(self._require_path(), start, count, options or None)

    def compact(self, **options):
        self.close()
        _vcol.compact(self._require_path(), options or None)

    # ---- Phase 1–4 backend extensions (stats, schema_diff, scan, take, filter, upsert, Arrow C Data)
    @staticmethod
    def version():
        return _vcol.version()

    @staticmethod
    def capabilities():
        return _vcol.capabilities()

    def stats(self, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.stats(self._require_path(), prof)

    def col_info(self, col, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.col_info(self._require_path(), col, prof)

    def schema_diff(self, other_path):
        return _vcol.schema_diff(self._require_path(), other_path)

    def head(self, n=10, cols=None):
        return self.load(cols=cols, start=0, count=n)

    def tail(self, n=10, cols=None):
        total = self.stats()["rows"]
        start = max(0, total - n)
        return self.load(cols=cols, start=start, count=total - start)

    def to_cuda(self, col, start=0, count=None, device=None, mask=False):
        """One column as a PyTorch tensor in the memory of an NVIDIA card, decoded there as far as that is faster: numbers, times, decimals (value * 10**places),
        codes of labels, arrays of one shape. The memory is PyTorch's. With mask=True: (tensor, mask), mask False where the value is null, None: no nulls.
        Without it a column with nulls is refused."""
        torch, table = _imp_torch(), self._ensure_open()
        about = table.card_ask(col, start, count)
        kinds = {"b1": "bool", "f2": "float16", "f4": "float32", "f8": "float64"}
        kind = getattr(torch, kinds.get(about["type"]) or ("uint" if about["type"][0] == "u" else "int") + str(8 * int(about["type"][1:])))
        device = torch.device("cuda" if device is None else device)
        if device.type != "cuda":
            raise ValueError("to_cuda needs a cuda device")
        rows = about["shape"][0]
        out = torch.empty(about["shape"], dtype=kind, device=device)
        valid = torch.empty(rows, dtype=torch.bool, device=device) if mask and about["may_null"] else None
        work = torch.empty(about["work"], dtype=torch.uint8, device=device) if about["work"] else None
        nulls = table.card_read(col, start, rows, out.data_ptr(), about["bytes"], valid.data_ptr() if valid is not None else 0, rows,
                                work.data_ptr() if work is not None else 0, about["work"])
        return (out, valid if nulls else None) if mask else out

    def scan(self, cols=None, batch_size=65536, batch_bytes=0, start=0, count=None, filter=None, match_all=True, version=0, threads=0):
        """Batches of rows as dicts: at most batch_size rows and, when given, about batch_bytes. filter: as in filter().
        The result is an iterator with rows() (the row numbers of the last batch), seek(row) and close()."""
        return _vcol.Scan(self._require_path(), cols, start, count, batch_size, batch_bytes, filter, match_all, self._profile, version, threads)

    def open_value(self, col, row, version=0):
        """One text, document or file as a binary file object that reads only the parts asked for."""
        return io.BufferedReader(_ValueReader(_vcol.Blob(self._require_path(), col, row, self._profile, version)), 1 << 20)

    def writer(self, mode="new", key=None, batch_rows=0, batch_bytes=0, **options):
        """Writes a table in batches. mode: new, append, upsert (needs key), update, delete. As a context manager it finishes at the end and
        aborts on an exception; a new table appears only when it is finished."""
        self.close()
        return VColWriter(self._require_path(), mode, key, batch_rows, batch_bytes, options or None)

    def copy(self, path, cols=None, filter=None, match_all=True, start=0, count=None, version=0, batch_size=0, **options):
        """Copies rows into a new table batch by batch, in memory for one batch only -> number of rows."""
        with self.scan(cols, batch_size, 64 << 20, start, count, filter, match_all, version) as rows, VColWriter(path, options=options or None) as w:
            w.write_scan(rows)
            return w.finish()

    def arrow_stream(self, cols=None, batch_size=65536, batch_bytes=0, start=0, count=None, filter=None, match_all=True, version=0, paths=False):
        """The batches of scan() for any Arrow library (pyarrow.RecordBatchReader.from_stream, polars, DuckDB)."""
        return ArrowBatches((self._require_path(), cols, start, count, batch_size, batch_bytes, filter, match_all, self._profile, version), paths)

    def __arrow_c_stream__(self, requested_schema=None):
        return self.arrow_stream().__arrow_c_stream__()

    def take(self, row_ids, cols=None, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.take(self._require_path(), row_ids, cols, prof)

    def filter(self, preds, match_all=True, profile=None):
        prof = self._profile if profile is None else profile
        return _vcol.filter(self._require_path(), preds, match_all, prof)

    def delete_rows(self, row_ids, **options):
        self.close()
        return _vcol.delete_rows(self._require_path(), row_ids, options or None)

    def upsert(self, key_col, columns, **options):
        self.close()
        return _vcol.upsert(self._require_path(), key_col, columns, options or None)

    # ---- changes and versions. Every change takes versioned=True, label=, scope= (a saved name or parts), purge="auto" | "now" | "later",
    # keep_days=n (what it deletes or replaces can be got back for n days)
    def update_rows(self, rows, columns, **options):
        self.close()
        return _vcol.update_rows(self._require_path(), rows, columns, options or None)

    def apply(self, ops, **options):
        """Many changes as one, all or none: ops are ("append", columns), ("update", rows, columns), ("delete", rows) and
        ("upsert", key, columns). Row numbers are those of the table before the call. Returns the version made or None."""
        made = _vcol.apply(self._require_path(), ops, options or None)
        self.close()
        return made

    def drop_columns(self, names, **options):
        self.close()
        return _vcol.drop_columns(self._require_path(), names, options or None)

    def at(self, version):
        """The table as it was right before change `version`."""
        return Table(self._require_path(), self._profile, version)

    def versions(self):
        return _vcol.versions(self._require_path())

    def versions_drop(self, before, **options):
        self.close()
        _vcol.versions_drop(self._require_path(), before, options or None)

    def versions_pack(self, deep=0, **options):
        """Rewrite all history as small as possible; reading an old value undoes at most `deep` differences (0: 16)."""
        self.close()
        _vcol.versions_pack(self._require_path(), deep, options or None)

    def changes_pending(self):
        return _vcol.changes_pending(self._require_path())

    def diff(self, from_version, to_version=0, scope=None):
        return json.loads(_vcol.diff(self._require_path(), from_version, to_version, scope))

    def restore(self, version, scope=None, **options):
        self.close()
        return _vcol.restore(self._require_path(), version, scope, options or None)

    def scope_save(self, name, parts):
        self.close()
        _vcol.scope_save(self._require_path(), name, parts)

    def scope_drop(self, name):
        self.close()
        _vcol.scope_drop(self._require_path(), name)

    def scopes(self):
        return json.loads(_vcol.scopes(self._require_path()))

    def arrow(self, columns=None, start=0, count=None, paths=False):
        """For any Arrow library. paths=True: a document column becomes a struct with one typed column per path."""
        return ArrowColumns(_vcol.export_arrow_capsule(self._require_path(), columns, start, count, paths=paths))

    def __arrow_c_array__(self, requested_schema=None):
        return _vcol.export_arrow_capsule(self._require_path())

    # ---- multi-format conversions (all backed by C in pyport.c)
    @classmethod
    def from_csv(cls, src, dst, **options):
        _vcol.from_csv(src, dst, options or None)
        return cls(dst)

    def to_csv(self, out_path, columns=None, limit=-1, row_id=False, escape=False):
        return _vcol.to_csv(self._require_path(), out_path, columns, limit, row_id, escape)

    @classmethod
    def from_tsv(cls, src, dst, **options):
        _vcol.from_tsv(src, dst, options or None)
        return cls(dst)

    def to_tsv(self, out_path, columns=None, limit=-1, row_id=False, escape=False):
        return _vcol.to_tsv(self._require_path(), out_path, columns, limit, row_id, escape)

    @classmethod
    def from_json(cls, src, dst, **options):
        _vcol.from_json(src, dst, options or None)
        return cls(dst)

    def to_json(self, out_path, columns=None, limit=-1):
        return _vcol.to_json(self._require_path(), out_path, columns, limit)

    @classmethod
    def from_jsonl(cls, src, dst, **options):
        _vcol.from_jsonl(src, dst, options or None)
        return cls(dst)

    def to_jsonl(self, out_path, columns=None, limit=-1, row_id=False):
        return _vcol.to_jsonl(self._require_path(), out_path, columns, limit, row_id)

    @classmethod
    def from_xlsx(cls, src, dst, sheet=None, no_names=False, **options):
        """A sheet of Excel (its name, or its number from 1; None: the first one) as a new file. no_names: the first row is data. Cells like #N/A become nulls."""
        _vcol.from_xlsx(src, dst, options or None, None if sheet is None else str(sheet), no_names)
        return cls(dst)

    def to_xlsx(self, out_path, columns=None, limit=-1, cut=False):
        """A workbook of Excel with this table. cut: texts of more than 32767 characters, the most a cell holds, are cut off instead of being an error."""
        return _vcol.to_xlsx(self._require_path(), out_path, columns, limit, cut)

    @classmethod
    def from_parquet(cls, src, dst, **options):
        _vcol.from_parquet(src, dst, options or None)
        return cls(dst)

    def to_parquet(self, out_path, columns=None, limit=-1, compression="zstd"):
        return _vcol.to_parquet(self._require_path(), out_path, columns, limit, compression)

    @classmethod
    def from_arrow(cls, src, dst, **options):
        _vcol.from_arrow(src, dst, options or None)
        return cls(dst)

    def to_arrow(self, out_path, columns=None, limit=-1):
        return _vcol.to_arrow(self._require_path(), out_path, columns, limit)

    @classmethod
    def from_flatbuffer(cls, src, dst, **options):
        _vcol.from_flatbuffer(src, dst, options or None)
        return cls(dst)

    def to_flatbuffer(self, out_path, columns=None, limit=-1):
        return _vcol.to_flatbuffer(self._require_path(), out_path, columns, limit)

    @staticmethod
    def convert(src, dst, from_fmt=None, to_fmt=None, **options):
        return _vcol.convert(src, dst, from_fmt, to_fmt, options or None)

    # ---- trees and graphs of other programs. Inside the file there is only Vcol's own layout
    @classmethod
    def from_graph(cls, source, path, format=None, append=False, names=None, directed=None, strict=False, **options):
        """Trees or graphs of another program into a file: the column "graph" or "tree", one row for each, and "about" with what belongs to the whole of it.

        source: the name of a file, or its content as bytes; .gz and .zst are opened. format: "graphml", "node-link" (JSON of NetworkX and D3), "mtx" (Matrix Market), "nested" (JSON
        objects with "children"), "newick" or "nexus"; or objects that other programs have dumped: "pickle", "marshal" (Python), "java", "v8" (JavaScript), "gob" (Go), "objects": one of them that
        says itself what it is. They become graphs of objects and references: nothing in them is run or imported, a class is only a name. None: by the ending of the name. names: {"id", "source", "target", "nodes", "edges", "children", "name", "length": the name that is
        used there}. directed: where the text does not say it. What had to be changed or left out comes as a warning, or with strict as an error. Nothing in such a file is run or fetched."""
        if not isinstance(source, (bytes, bytearray, memoryview)):
            format = format or _format_of(str(source))
            with open(source, "rb") as f:
                source = f.read()
        elif format is None:
            raise ValueError("bytes need a format")
        _warn(_vcol.graph_in(source, str(path), format, dict(names or {}, directed=directed, strict=strict), append, options or None))
        return cls(path)

    def to_graph(self, format, out_path=None, column=None, row=None, names=None, strict=False):
        """Trees or graphs as a text for other programs: the formats of from_graph, and "dot", "edges", "nodes", "parents" (CSV). column: None is the only one that fits; row: one
        of them, None: all. -> the text, or None when it goes to out_path."""
        text, notes = _vcol.graph_out(self._require_path(), format, column, row or 0, -1 if row is None else 1, dict(names or {}, strict=strict))
        _warn(notes)
        if out_path is None:
            return text.decode("utf-8")
        with open(out_path, "wb") as f:
            f.write(text)

    def graph_arrays(self, column=None, row=None, masks=False):
        """Trees or graphs as arrays, all rows together or one: a dict that create() and append() take again. Whole numbers are memoryviews, which numpy.asarray takes without a copy;
        fields are {"kind": type, "values": ..}, texts lists. Fields of arrays have "element", "shape" (of each) and the bytes of all of them. Nulls among numbers make a list, or
        with masks they stay a memoryview, and "valid" says which are there. Changes that wait in the file are in it."""
        return _vcol.graph_arrays(self._require_path(), column, row or 0, -1 if row is None else 1, masks)

    @classmethod
    def from_networkx(cls, graphs, path, append=False, **options):
        """One graph of NetworkX, or a list of them, into a file. Attributes become fields: numbers, texts, True and False, None, and lists and dicts of them; anything else is an error."""
        text = "\n".join(json.dumps(_node_link(g)) for g in (graphs if isinstance(graphs, (list, tuple)) else [graphs]))
        return cls.from_graph(text.encode(), path, "node-link", append, **options)

    def to_networkx(self, column=None, row=0):
        """One graph as a graph of NetworkX. Fields without a value are left out. Edges with any number of nodes become nodes with "vcol:edge", which from_networkx turns back."""
        import networkx
        return _of_node_link(networkx, json.loads(self.to_graph("node-link", None, column, row)))

    @classmethod
    def from_scipy(cls, matrix, path, weight="weight", directed=True, append=False, **options):
        """A sparse matrix of SciPy: an edge from its row to its column for each entry that is stored. directed=False: the matrix is symmetric, and its lower half is taken."""
        m = matrix.tocoo()
        n, k = m.shape
        s, d, v = m.row, m.col, m.data
        if not directed:
            if n != k:
                raise ValueError("a matrix without directions is square")
            keep = s >= d
            s, d, v = d[keep], s[keep], v[keep]
        spec = {"kind": "graph", "node_ends": [n if n == k else n + k], "edge_ends": [len(s)], "source": s.astype("int64"), "target": d.astype("int64") + (0 if n == k else n), "directed": bool(directed),
                "edges": {weight: {"kind": {"b": "bool"}.get(v.dtype.kind, v.dtype.kind + str(8 * v.dtype.itemsize)), "values": v}}}
        if n != k:
            spec["node_kind"] = {"kind": "labels", "levels": ["row", "column"], "values": [0] * n + [1] * k}
        if append:
            cls(path).append({"graph": spec}, **options)
            return cls(path)
        return cls.create(path, {"graph": spec}, **options)

    def to_scipy(self, column=None, row=0, weight="weight"):
        """One graph as a sparse matrix of SciPy (coo_array): the field weight of each edge, or 1 without such a field. Edges without a direction stand there both ways."""
        import numpy
        import scipy.sparse
        a = self.graph_arrays(column, row)
        if a["kind"] != "graph" or "source" not in a:
            raise ValueError("a matrix needs a graph whose edges join two nodes")
        s, d, n = numpy.asarray(a["source"]), numpy.asarray(a["target"]), a["node_ends"][0] if len(a["node_ends"]) else 0
        f = a["edges"].get(weight)
        if isinstance(f, dict) and None in f["values"]:
            raise ValueError("%r is null on some edges" % weight)
        v = numpy.asarray(f["values"]) if isinstance(f, dict) and f["kind"] != "json" else numpy.ones(len(s))
        if a["directed"] is not True:
            both = (s != d) & (numpy.ones(len(s), bool) if a["directed"] is False else ~numpy.asarray(a["directed"]))
            s, d, v = numpy.concatenate([s, d[both]]), numpy.concatenate([d, s[both]]), numpy.concatenate([v, v[both]])
        k = a.get("node_kind") or {"levels": [], "values": []}
        k = [k["levels"][c] for c in k["values"]]
        rows = k.count("row")
        if rows and k == ["row"] * rows + ["column"] * (n - rows) and (not len(s) or (s.max() < rows and d.min() >= rows)):
            return scipy.sparse.coo_array((v, (s, d - rows)), shape=(rows, n - rows))
        return scipy.sparse.coo_array((v, (s, d)), shape=(n, n))

    @classmethod
    def from_pyg(cls, data, path, append=False, **options):
        """Data or HeteroData of PyTorch Geometric, or a list of them (a data set), into a file: a row for each. to_pyg gives the same again, on the CPU.

        "graph" holds the graphs. What belongs to nodes or edges are fields of them, in a HeteroData with the type before the name: "paper.x", "author__writes__paper.edge_attr". Edges that
        stand there both ways with the same data, sorted as to_undirected() leaves them, are stored once, without direction. Tensors of a whole graph are columns of their own, for
        example "y"; "about" says what else is needed to make the same object. Anything that has no place, such as a SparseTensor, is an error."""
        columns = _pyg_in(list(data) if isinstance(data, (list, tuple)) else [data])
        if append:
            cls(path).append(columns, **options)
            return cls(path)
        return cls.create(path, columns, **options)

    def to_pyg(self, column=None, row=0):
        """One graph for PyTorch Geometric, or with row None a list of all. What from_pyg stored comes back as it was. Any other graph becomes a Data: fields of nodes keep their names, those of
        edges begin with "edge_", numbers are tensors and everything else lists; kinds are node_type and edge_type, whose names are in node_type_names and edge_type_names."""
        a = self.graph_arrays(column, row, True)
        if a["kind"] != "graph" or "source" not in a:
            raise ValueError("PyTorch Geometric takes graphs whose edges join two nodes")
        names = self.columns()
        read = lambda c: self.read_column(c, row or 0, None if row is None else 1)
        out = _pyg_out(a, read("about") if "about" in names else None, lambda c: read(c) if c in names else None)
        return out if row is None else out[0]

    # ---- container / FEC5 / repair
    def is_container(self):
        return _vcol.is_container(self._require_path())

    def state(self):
        return _vcol.state(self._require_path())

    def verify_chain(self):
        return _vcol.verify_chain(self._require_path())

    def repair(self, fix=False, backup=None):
        self.close()
        return _vcol.repair(self._require_path(), fix, backup)

    def fec_add(self, fec_pct=10):
        self.close()
        _vcol.fec_add(self._require_path(), fec_pct)

    def fec_verify(self):
        return _vcol.fec_verify(self._require_path())

    def fec_repair(self, fix=True):
        self.close()
        return _vcol.fec_repair(self._require_path(), fix)

    # ---- signatures
    @staticmethod
    def keygen(private_path, public_path, password=None):
        return _vcol.keygen(private_path, public_path, password)

    def sign(self, private_path, sig_path=None, password=None):
        return _vcol.sign(self._require_path(), private_path, sig_path, password)

    def check_sig(self, public_path, sig_path=None):
        return _vcol.check_sig(self._require_path(), public_path, sig_path)

    def read_verified(self, public_path, sig_path=None):
        """the bytes of the file; the signature was checked on exactly these bytes"""
        return _vcol.read_verified(self._require_path(), public_path, sig_path)

    # ---- DTR5 & runtime helpers
    @staticmethod
    def year_encode(year):
        return _vcol.year_encode(year)

    @staticmethod
    def year_decode(code):
        return _vcol.year_decode(code)

    @staticmethod
    def epoch_to_dt(value, unit=8):
        return _vcol.epoch_to_dt(value, unit)

    @staticmethod
    def dt_to_epoch(dt, unit=8):
        return _vcol.dt_to_epoch(dt, unit)

    @staticmethod
    def configure(limit_mb=None, untrusted=False, no_mmap=None):
        _vcol.configure(limit_mb, untrusted, no_mmap)

    @staticmethod
    def set_no_mmap(flag):
        _vcol.set_no_mmap(flag)

    @staticmethod
    def get_no_mmap():
        return _vcol.get_no_mmap()

    @staticmethod
    def type_name(dtype):
        return _vcol.type_name(dtype)

    @staticmethod
    def format_name(fmt_id):
        return _vcol.format_name(fmt_id)

    @staticmethod
    def format_of(data):
        return _vcol.format_of(data)

    @staticmethod
    def is_vcol_file(path):
        return _vcol.is_vcol_file(path)

    @staticmethod
    def has_vcol_header(data):
        return _vcol.has_vcol_header(data)

    # ---- pandas / numpy / pytorch adapters (lazy imports, zero overhead when unused)
    def to_dataframe(self, cols=None, start=0, count=None, threads=0):
        pd = _imp_pandas()
        return pd.DataFrame(self.read_dict(cols, start, count, threads))

    def to_series(self, col=0, start=0, count=None):
        pd = _imp_pandas()
        name = self.columns()[col] if isinstance(col, int) else col
        return pd.Series(self._array(col, start, count), name=name)

    def _array(self, col, start, count):
        """A number column as an array of the type a list of its values would get, without a Python object per value; other columns as a list."""
        got = self._ensure_open().read_array(col, start, count)
        if got is None:
            name = self.columns()[col] if isinstance(col, int) else col
            if self.schema().get(name) == "complex":                  # two number columns; arrays and whole numbers stay lists
                part = [self._ensure_open().read_array(name + p, start, count) for p in (".re", ".im")]
                if None not in part and part[0][0] in ("<f2", "<f4", "<f8"):
                    np = _imp_numpy()
                    re, im = (np.frombuffer(p[1], dtype=p[0]) for p in part)
                    z = np.empty(len(re), "c16" if part[0][0] == "<f8" else "c8")
                    z.real, z.imag = re, im
                    return z
            return self.read_column(col, start, count)
        if got[0] == "<u8" or got[0] == "<f2":
            return self.read_column(col, start, count)
        np = _imp_numpy()
        kind = got[0][1]
        return np.frombuffer(got[1], dtype="?" if kind == "b" else got[0]).astype("?" if kind == "b" else "f8" if kind == "f" else "i8", copy=False)

    @classmethod
    def from_dataframe(cls, path, df, **options):
        return cls.create(path, {str(c): _values(df[c]) for c in df.columns}, **options)

    def to_numpy(self, col=None, cols=None, start=0, count=None, threads=0, dtype=None):
        np = _imp_numpy()
        if col is not None:
            return np.asarray(self._array(col, start, count), dtype=dtype)
        data = self.read_columns(cols, start, count, threads)
        if len(data) == 1:
            return np.asarray(data[0], dtype=dtype)
        return np.column_stack([np.asarray(c, dtype=dtype) for c in data])

    @classmethod
    def from_numpy(cls, path, arr, columns=None, **options):
        if isinstance(arr, dict):
            return cls.create(path, {str(k): _values(v) for k, v in arr.items()}, **options)
        if arr.ndim == 1:
            name = columns[0] if columns else "c0"
            return cls.create(path, {name: _values(arr)}, **options)
        names = list(columns) if columns else [f"c{i}" for i in range(arr.shape[1])]
        return cls.create(path, {names[i]: _values(arr[:, i]) for i in range(arr.shape[1])}, **options)

    def __array__(self, dtype=None, copy=None):
        np = _imp_numpy()
        arr = self.to_numpy(dtype=dtype)
        return arr.copy() if copy else np.asarray(arr, dtype=dtype)

    def to_tensor(self, col=None, cols=None, start=0, count=None, threads=0, dtype=None, device=None):
        torch = _imp_torch()
        data = self.read_column(col, start, count) if col is not None else self.read_columns(cols, start, count, threads)
        return torch.as_tensor(data, dtype=dtype, device=device)

    @classmethod
    def from_tensor(cls, path, tensor, columns=None, **options):
        if isinstance(tensor, dict):
            return cls.create(path, {str(k): v.detach().cpu().tolist() for k, v in tensor.items()}, **options)
        t = tensor.detach().cpu()
        if t.ndim == 1:
            name = columns[0] if columns else "c0"
            return cls.create(path, {name: t.tolist()}, **options)
        names = list(columns) if columns else [f"c{i}" for i in range(t.shape[1])]
        return cls.create(path, {names[i]: t[:, i].tolist() for i in range(t.shape[1])}, **options)


def _values(v):
    """Numbers stay one block of memory; everything else becomes a list."""
    kind = getattr(getattr(v, "dtype", None), "kind", None)
    if kind in ("b", "i", "u", "f", "c") and v.dtype not in ("f2", "clongdouble") and type(v.dtype).__module__.split(".")[0] == "numpy":
        return _imp_numpy().ascontiguousarray(v)
    if hasattr(v, "notna"):  # pandas marks a missing text as NaN
        v = v.astype(object).where(v.notna(), None)
    return v.tolist()


def _imp_pandas():
    import pandas as pd
    return pd


def _imp_numpy():
    import numpy as np
    return np


def _imp_torch():
    import torch
    return torch


def _imp_duckdb():
    import duckdb
    return duckdb


def _sql_ident(name):
    return '"' + str(name).replace('"', '""') + '"'


def _duckdb_sql_type(values):
    kind = None
    for value in values:
        if value is None:
            continue
        if isinstance(value, bool):
            this = "BOOLEAN"
        elif isinstance(value, int):
            this = "BIGINT"
        elif isinstance(value, float):
            this = "DOUBLE"
        elif isinstance(value, (bytes, bytearray)):
            this = "BLOB"
        else:
            this = "VARCHAR"
        if kind is None:
            kind = this
        elif kind != this:
            return "VARCHAR"
    return kind or "VARCHAR"


def _duckdb_source(data):
    try:
        import pyarrow as pa
        return pa.table(data)
    except Exception:
        pass
    try:
        import pandas as pd
        return pd.DataFrame(data)
    except Exception:
        pass
    try:
        import numpy as np
        arrays = {}
        for key, values in data.items():
            arrays[key] = np.array(values, dtype=object)
        return arrays
    except Exception:
        return data


def _register_vcol_data(con, name, data):
    source = _duckdb_source(data)
    try:
        con.register(name, source)
        return
    except Exception:
        pass
    cols = list(data)
    table = _sql_ident(name)
    if not cols:
        con.execute("CREATE OR REPLACE TABLE %s (dummy INTEGER)" % table)
        return
    defs = ", ".join("%s %s" % (_sql_ident(c), _duckdb_sql_type(data[c])) for c in cols)
    con.execute("CREATE OR REPLACE TABLE %s (%s)" % (table, defs))
    n = len(data[cols[0]])
    if not n:
        return
    insert = "INSERT INTO %s SELECT %s" % (table, ", ".join("unnest(?::%s[])" % _duckdb_sql_type(data[c]) for c in cols))
    for i in range(0, n, 65536):
        con.execute(insert, [data[c][i:i + 65536] for c in cols])


def read_vcol(path, columns=None, lookup=None, profile=2):
    return _vcol.read_vcol(path, columns, lookup, profile)


def patch_pandas():
    """Allow pd.DataFrame(vc), pd.Series(vc), pd.read_vcol(), df.to_vcol(), s.to_vcol()."""
    try:
        pd = _imp_pandas()
    except ImportError:
        return False
    if getattr(pd, "_vcol_patched", False):
        return True

    orig_df_init = pd.DataFrame.__init__
    orig_s_init = pd.Series.__init__

    def _df_init(self, data=None, *args, **kwargs):
        if isinstance(data, VColio):
            data = data.read_dict()
        orig_df_init(self, data, *args, **kwargs)

    def _s_init(self, data=None, *args, **kwargs):
        if isinstance(data, VColio):
            if "name" not in kwargs or kwargs["name"] is None:
                kwargs["name"] = data.columns()[0]
            data = data.read_column(0)
        orig_s_init(self, data, *args, **kwargs)

    def _read_vcol(path, cols=None, start=0, count=None, threads=0, profile=2):
        return pd.DataFrame(_vcol.load(path, cols, start, count, threads, profile))

    def _df_to_vcol(self, path, **options):
        return VColio.from_dataframe(path, self, **options)

    def _s_to_vcol(self, path, **options):
        name = str(self.name) if self.name is not None else "c0"
        return VColio.create(path, {name: self.tolist()}, **options)

    pd.DataFrame.__init__ = _df_init
    pd.Series.__init__ = _s_init
    pd.read_vcol = _read_vcol
    pd.DataFrame.to_vcol = _df_to_vcol
    pd.Series.to_vcol = _s_to_vcol
    pd._vcol_patched = True
    return True


def patch_numpy():
    """Add np.load_vcol() and np.save_vcol() (np.array(vc) works via VColio.__array__)."""
    try:
        np = _imp_numpy()
    except ImportError:
        return False
    if getattr(np, "_vcol_patched", False):
        return True

    def _load_vcol(path, col=None, cols=None, start=0, count=None, threads=0, dtype=None):
        with VColio(path) as vc:
            return vc.to_numpy(col=col, cols=cols, start=start, count=count, threads=threads, dtype=dtype)

    def _save_vcol(path, arr, columns=None, **options):
        return VColio.from_numpy(path, arr, columns=columns, **options)

    np.load_vcol = _load_vcol
    np.save_vcol = _save_vcol
    np._vcol_patched = True
    return True


def patch_torch():
    """Allow torch.tensor(vc), torch.as_tensor(vc), torch.load_vcol(), torch.save_vcol(), t.to_vcol()."""
    try:
        torch = _imp_torch()
    except ImportError:
        return False
    if getattr(torch, "_vcol_patched", False):
        return True

    orig_tensor = torch.tensor
    orig_as_tensor = torch.as_tensor

    def _tensor(data, *args, **kwargs):
        if isinstance(data, VColio):
            return data.to_tensor(dtype=kwargs.get("dtype"), device=kwargs.get("device"))
        return orig_tensor(data, *args, **kwargs)

    def _as_tensor(data, *args, **kwargs):
        if isinstance(data, VColio):
            return data.to_tensor(dtype=kwargs.get("dtype"), device=kwargs.get("device"))
        return orig_as_tensor(data, *args, **kwargs)

    def _load_vcol(path, col=None, cols=None, start=0, count=None, threads=0, dtype=None, device=None):
        with VColio(path) as vc:
            return vc.to_tensor(col=col, cols=cols, start=start, count=count, threads=threads, dtype=dtype, device=device)

    def _save_vcol(path, tensor, columns=None, **options):
        return VColio.from_tensor(path, tensor, columns=columns, **options)

    def _t_to_vcol(self, path, columns=None, **options):
        return VColio.from_tensor(path, self, columns=columns, **options)

    torch.tensor = _tensor
    torch.as_tensor = _as_tensor
    torch.load_vcol = _load_vcol
    torch.save_vcol = _save_vcol
    torch.Tensor.to_vcol = _t_to_vcol
    torch._vcol_patched = True
    return True


def _vcol_view_name(path):
    import hashlib
    digest = hashlib.sha1(os_path_abspath(path).encode("utf-8")).hexdigest()[:16]
    return "_vcol_" + digest


def os_path_abspath(path):
    import os
    return os.path.abspath(path)


def _register_vcol_query(con, query):
    import re
    if not isinstance(query, str):
        return query
    pattern = re.compile(
        r"""read_vcol\s*\(\s*(['"])(.+?)\1\s*\)|(['"])([^'"]+\.vcol)\3""",
        re.IGNORECASE,
    )

    def repl(match):
        path = match.group(2) or match.group(4)
        name = _vcol_view_name(path)
        _register_vcol_data(con, name, read_vcol(path))
        return name

    return pattern.sub(repl, query)


class _VcolDuckConnection:
    """Proxy around a DuckDB connection: sql/execute accept .vcol paths."""

    def __init__(self, con):
        object.__setattr__(self, "_con", con)

    def __getattr__(self, name):
        return getattr(self._con, name)

    def execute(self, query, *args, **kwargs):
        return self._con.execute(_register_vcol_query(self._con, query), *args, **kwargs)

    def sql(self, query, *args, **kwargs):
        return self._con.sql(_register_vcol_query(self._con, query), *args, **kwargs)

    def read_vcol(self, path, lookup=None, columns=None):
        name = _vcol_view_name(path)
        _register_vcol_data(self._con, name, read_vcol(path, columns=columns, lookup=lookup))
        return self._con.sql("SELECT * FROM " + name)


def _wrap_duckdb_connection(con):
    if isinstance(con, _VcolDuckConnection):
        return con
    return _VcolDuckConnection(con)


def patch_duckdb():
    """Let the duckdb package read .vcol files via read_vcol and SQL paths."""
    try:
        duckdb = _imp_duckdb()
    except ImportError:
        return False
    if getattr(duckdb, "_vcol_patched", False):
        return True

    orig_connect = duckdb.connect
    orig_sql = getattr(duckdb, "sql", None)
    orig_execute = getattr(duckdb, "execute", None)

    def connect(*args, **kwargs):
        return _wrap_duckdb_connection(orig_connect(*args, **kwargs))

    def read_vcol_mod(path, lookup=None, columns=None):
        con = _wrap_duckdb_connection(duckdb.default_connection())
        return con.read_vcol(path, lookup=lookup, columns=columns)

    def sql(query, *args, **kwargs):
        con = _wrap_duckdb_connection(duckdb.default_connection())
        return con.sql(query, *args, **kwargs)

    def execute(query, *args, **kwargs):
        con = _wrap_duckdb_connection(duckdb.default_connection())
        return con.execute(query, *args, **kwargs)

    duckdb.connect = connect
    duckdb.read_vcol = read_vcol_mod
    if orig_sql is not None:
        duckdb.sql = sql
    if orig_execute is not None:
        duckdb.execute = execute
    duckdb._vcol_patched = True
    return True


def patch_all():
    """Apply pandas, numpy, pytorch, and duckdb overrides where installed."""
    return {
        "pandas": patch_pandas(),
        "numpy": patch_numpy(),
        "torch": patch_torch(),
        "duckdb": patch_duckdb(),
    }


# ---- code that nothing runs (SPEC 19.23). Here live functions are only looked at: their attributes, and what dis lists
def _constant(v, inner, deep=0):
    """a constant of a method as JSON; what JSON has no form for is an object with one name"""
    if v is None or v is True or v is False:
        return v
    kind = type(v)
    if kind is str:
        try:
            v.encode()
            return v
        except UnicodeEncodeError:
            return {"text": v.encode("utf-8", "surrogatepass").hex()}
    if kind is int:
        return v if v.bit_length() <= 1024 else {"int": hex(v)}
    if kind is float:
        return v if v - v == 0 else {"float": repr(v)}
    if kind is bytes:
        return {"bytes": v.hex()}
    if kind is complex:
        return {"complex": [_constant(v.real, inner), _constant(v.imag, inner)]}
    if v is Ellipsis:
        return {"name": "Ellipsis"}
    if deep < 50:
        if kind is tuple:
            return {"tuple": [_constant(x, inner, deep + 1) for x in v]}
        if kind is frozenset:
            return {"set": sorted((_constant(x, inner, deep + 1) for x in v), key=lambda x: json.dumps(x, sort_keys=True))}
        if kind is slice:
            return {"slice": [_constant(x, inner, deep + 1) for x in (v.start, v.stop, v.step)]}
    if kind is type(_constant.__code__) and inner:
        return {"method": inner(v)}
    return {"unknown": kind.__name__}


def _instructions(code):
    """what dis lists, and the catches, with instructions counted from 0"""
    import dis
    named = set(dis.hasname) | set(dis.haslocal) | set(dis.hasfree)
    book = dis.Bytecode(code)
    ins = list(book)
    at = {x.offset: k for k, x in enumerate(ins)}
    out = []
    for x in ins:
        said = x.argval if x.opcode in named else None
        effect = dis.stack_effect(x.opcode, x.arg if x.opcode in dis.hasarg else None, jump=False)
        out.append([x.opname, x.arg or 0, list(said) if isinstance(said, tuple) else said, at.get(x.jump_target), x.line_number or 0, effect])
    return out, [[at.get(e.start, len(ins)), at.get(e.end, len(ins)), at.get(e.target, len(ins)), e.depth, int(e.lasti)] for e in book.exception_entries]


def code_of(what, source=False):
    """A function, a method, a class or a code object -> its methods in words, for a column {"kind": "code", "values": [..]}.

    Nothing is called, compiled or imported: the instructions that Python has already made are listed and written down as words of
    Vcol. Nothing in Vcol can run them, and nothing turns them back into Python. Instructions of CPython 3.14 become words; with
    another version, or for an instruction that is not known, a method keeps its name, its constants and the reason.
    source=True: with the source text, where its file is still there."""
    import sys
    version = "%s %d.%d" % (sys.implementation.name, *sys.version_info[:2])
    here = version == "cpython 3.14"
    kind_of_code = type(_constant.__code__)
    methods, todo = [], []

    def add(code, about, text=None):
        n, k = code.co_argcount, code.co_kwonlyargcount
        about = dict(about, arguments=list(code.co_varnames[:n + k]), flags=code.co_flags, line=code.co_firstlineno)
        if code.co_posonlyargcount:
            about["positional only"] = code.co_posonlyargcount
        if k:
            about["keyword only"] = k
        for bit, name in ((4, "rest"), (8, "keywords")):
            if code.co_flags & bit:
                about[name] = code.co_varnames[n + k + (name == "keywords" and code.co_flags & 4 != 0)]
        for name, those in (("cells", code.co_cellvars), ("free", code.co_freevars)):
            if those:
                about[name] = list(those)
        methods.append({"id": getattr(code, "co_qualname", code.co_name), "about": about})
        if text is not None:
            methods[-1]["source"] = text
        todo.append(code)
        return len(methods) - 1

    def text_of(x):
        if not source:
            return None
        import inspect as look
        try:
            return look.getsource(x)
        except (OSError, TypeError):
            return None

    def function(f, about):
        code = getattr(f, "__code__", None)
        if type(code) is not kind_of_code:
            return
        for key, value in (("defaults", getattr(f, "__defaults__", None)), ("keyword defaults", getattr(f, "__kwdefaults__", None))):
            if value:
                about = dict(about, **{key: {k: _constant(v, None) for k, v in value.items()} if isinstance(value, dict) else [_constant(v, None) for v in value]})
        add(code, about, text_of(f))

    about = {"language": version, "python": "%d.%d.%d" % sys.version_info[:3]}
    if isinstance(what, type):
        about.update({"class": what.__qualname__, "module": what.__module__, "bases": ["%s.%s" % (b.__module__, b.__qualname__) for b in what.__bases__]})
        for name, x in vars(what).items():
            if isinstance(x, (staticmethod, classmethod)):
                function(x.__func__, {"name": name, "as": type(x).__name__})
            elif isinstance(x, property):
                for part, f in (("get", x.fget), ("set", x.fset), ("delete", x.fdel)):
                    if f is not None:
                        function(f, {"name": name, "as": "property " + part})
            else:
                function(x, {"name": name})
    elif type(what) is kind_of_code:
        add(what, {})
    else:
        what = getattr(what, "__func__", what)
        if type(getattr(what, "__code__", None)) is not kind_of_code:
            raise TypeError("code_of takes a function, a class or a code object written in Python, not %r" % type(what).__name__)
        about["module"] = getattr(what, "__module__", None)
        function(what, {})
    done = 0
    while done < len(todo):                                    # a method inside of another always comes behind it
        code, m = todo[done], methods[done]
        m["constants"] = [_constant(v, lambda c: add(c, {})) for v in code.co_consts]
        m["instructions"], m["catches"] = _instructions(code) if here else ([], [])
        done += 1
    return {"language": version, "about": about, "methods": methods}


def inspect(path, profile=2):
    return _vcol.inspect(path, profile)


def dump(path, out_path, columns=None, where=None, format="csv", limit=-1, row_id=False, escape=False):
    return _vcol.dump(path, out_path, columns, where, format, limit, row_id, escape)


def advise(path):
    return _vcol.advise(path)


def verify_file(path):
    return _vcol.verify_file(path)


def configure(limit_mb=None, untrusted=False, no_mmap=None):
    _vcol.configure(limit_mb, untrusted, no_mmap)


def untrusted():
    configure(untrusted=True)


def box_program(path):
    """Files from others that are not in the safe class (compressed ones, tables with old versions, documents, archives) are refused by open_safe, unless a
    program is named here that unpacks them: the program vcol of the same version. It runs as a process of its own that sees only the bytes of the file and can do
    nothing but send bytes back (Linux on x86-64 and ARM64, macOS, FreeBSD, OpenBSD); what comes back is checked like any other file. None: the one that VCOL_BOX in the environment names,
    or none. For all threads."""
    _vcol.box_program(path)


def open_safe(path, keys=None, schema=None, sig_path=None, parts=False, no_nan=False, limits=None, secret=None, file=None, min_version=0, seal_keys=None,
              seal_password=None, need_seal=False, min_seal=0, seal_set=None, trust_sealed=False):
    """A file from anyone: read into private memory and checked whole, every byte and value of it, before anything is returned.
    Only files written with safe=True pass, also with rows added or changed in place since (without versions), and tables of a database whose
    "storage" has "safe": true (path: file + "\\x1f" + database + "\\x1f" + table); such files are read piece by piece. Others: box_program. Repair
    bytes are ignored. keys: public key files, one of which must have signed the file (inside it, see sign_inside, else sig_path or path + ".sig");
    the fingerprint of the one that did is in .signed_by, and what it signed inside (file, time, version) in .signed. file and min_version: the name
    and the lowest version that must be signed, so that an old or another file of the same signer is refused. parts=True: a file written with
    hashes=True is not read whole: its description is checked now, and every group of rows right when it is read, from a copy. Such a file may be
    larger than the memory; a changed part is found when it is read. secret: 32 bytes, for an encrypted file (seal). schema: [{"name": .., "type":
    ..}, ..] that the columns must have. limits: max_file_bytes (4 GiB), max_rows, max_columns, max_decoded. seal_keys: files NAME.pub or NAME.key,
    one of which must have sealed the file (vcol seal); seal_password: the password it was sealed with, or that of the private keys; who it was is in
    .sealed_by. They also open what is encrypted or has a hidden structure. need_seal: a file without a seal is refused; min_seal: the lowest number
    of a seal; seal_set: the lookup file (*.ptn.lku) of the sealed set that the file belongs to. trust_sealed=True: whoever sealed it is trusted with
    what is in it. Then other files than safe ones are taken too, also tables of a database or an archive (path: file + "\\x1f" + database + "\\x1f" +
    table): every byte is compared with the seal by the reader in Rust, but decoded by the readers in C. The reader in Rust (no unsafe code) checks
    the file first, always; C code only ever sees bytes that it accepted.
    What comes back reads from the checked copy and knows no path, so nothing can go around the check."""
    if schema is not None and not isinstance(schema, str):
        schema = json.dumps(schema)
    out = VColio()
    out._table, who, names, by = _vcol.open_safe(path, keys, schema, sig_path, parts, no_nan, limits, secret, file, min_version, seal_keys, seal_password, need_seal,
                                                 min_seal, seal_set, trust_sealed)
    out.signed_by = who or None
    out.sealed_by = by or None
    out.signed = dict(line.split("=", 1) for line in names.split("\n") if line)
    return out


def sign_inside(path, private_path, file=None, time="now", version=None, password=None):
    """Signs a safe file with a block behind it, and with it a name, a time ("now", "YYYY-MM-DDTHH:MM:SSZ" or None) and a version; returns the fingerprint.
    Up to 8 keys can sign one file; the later ones sign what is there already (file=None, time=None)."""
    return _vcol.sign_inside(path, private_path, file, time, version, password)


def sign_remove(path):
    """Takes the signatures inside a file off."""
    _vcol.sign_remove(path)


def seal(path, out, secret):
    """Encrypts a file (ChaCha20-Poly1305, 32 secret bytes, for example os.urandom(32)). It hides the file; who made it is what a signature says."""
    _vcol.seal(path, out, secret)


def unseal(path, out, secret):
    """Decrypts it again into a file."""
    _vcol.unseal(path, out, secret)


def open_sealed(path, secret):
    """An encrypted file of our own as a table; nothing decrypted is written to the disk. For files from others: open_safe(path, secret=...)."""
    out = VColio()
    out._table = _vcol.open_sealed(path, secret)
    return out


__all__ = [
    "Archive",
    "Versions",
    "permissions",
    "set_permissions",
    "Work",
    "work",
    "blocks",
    "dataset",
    "config",
    "identity",
    "filelog",
    "descriptions",
    "package",
    "nested",
    "autosave",
    "seals",
    "users",
    "replica",
    "folder",
    "mount",
    "lease",
    "channel",
    "tidy",
    "nodes",
    "far",
    "machine",
    "graphs",
    "about",
    "files",
    "addon",
    "view",
    "link",
    "excel",
    "partitions",
    "tables",
    "history",
    "table_address",
    "write_tables",
    "submit",
    "work_state",
    "work_limits",
    "work_drain",
    "VColio",
    "VcolError",
    "Table",
    "VCOL_HDR_MAGIC",
    "VCOL_HDR_VERSION",
    "inspect",
    "dump",
    "advise",
    "verify_file",
    "configure",
    "untrusted",
    "box_program",
    "open_safe",
    "sign_inside", "sign_remove", "seal", "unseal", "open_sealed",
    "read_vcol",
    "patch_pandas",
    "patch_numpy",
    "patch_torch",
    "patch_duckdb",
    "patch_all",
    "W5I_NUMBERS", "W5I_DATETIME", "W5I_TEXT", "W5I_CHAR", "W5I_DECIMAL",
    "W5I_LABELS", "W5I_DOCS", "W5I_TABLE", "W5I_ARRAY", "W5I_FILES",
    "W5I_CLIPS", "W5I_URL", "W5I_EMAIL", "W5I_PHONE",
    "W5I_STRUCT", "W5I_COMPLEX", "W5I_FRACTION", "W5I_BYTES", "W5I_ENUM",
    "W5V_NUMBERS", "W5V_DATETIME", "W5V_DECIMAL", "W5V_CHAR", "W5V_LABELS",
    "W5V_BYTES", "W5V_ARRAY", "W5V_CLIPS",
    "W5T_TEXT", "W5T_JSON", "W5T_YAML", "W5T_AV", "W5T_TABLE", "W5T_DECIMAL",
    "W5T_BYTE", "W5T_BYTES", "W5T_STRUCT", "W5T_ENUM",
]


# ---- what the library does: its log, an audit trail, crash reports. All of it is done in C; VCOL_LOG, VCOL_LOG_DIR, VCOL_AUDIT and VCOL_CRASH work without these calls.

def _log(what, **options):
    return _vcol.log(what, json.dumps({k: v for k, v in options.items() if v is not None}))


def log_start(level=None, dir=None, limits=None, **options):
    """Starts the log: to files in dir, else to stderr. level: "info" or "info,wal=trace". limits: see log_limits. Others: app, sync, queue_slots,
    drop_oldest, hide_names, with_error_text, no_env, no_output."""
    _log(_vcol.LOG_START, level=level, dir=dir if dir is None else str(dir), limits=limits, **options)


def log_stop():
    """Writes what is left and ends the log. It ends by itself with the interpreter."""
    _log(_vcol.LOG_STOP)


def log_flush(timeout=5.0):
    """Returns when all that was logged before is written. Not from inside a logging handler that gets records of vcol."""
    _log(_vcol.LOG_FLUSH, timeout_ms=int(timeout * 1000))


_LEVELS = {"trace": 5, "debug": 10, "info": 20, "warn": 30, "error": 40, "fatal": 50}


def log_to(logger=None, level=None, name="python"):
    """Records of the library go to a logger of Python's logging (none: "vcol"), as record.vcol also with all their fields. Starts the log if
    needed; it cannot be used with sync=True. The handlers run in the thread of the log and hold up neither the library nor the program."""
    import logging
    from datetime import datetime
    target = logger if logger is not None else logging.getLogger("vcol")

    def batch(records):
        for r in json.loads(records):
            no = _LEVELS.get(r["level"], 20)
            if not target.isEnabledFor(no):
                continue
            more = [f"{k}={v}" for k, v in r.get("fields", {}).items()]
            if "code" in r:
                more.append("code=" + r["code"])
            text = " ".join([r["sub"] + ": " + r["msg"], *more])
            rec = target.makeRecord(target.name, no, r.get("file", ""), r.get("line", 0), text, (), None, r.get("func"), {"vcol": r})
            rec.created = datetime.fromisoformat(r["time"].replace("Z", "+00:00")).timestamp()      # when it happened, not when it came here
            rec.msecs = rec.created % 1 * 1000
            target.handle(rec)

    _vcol.log_to(batch, level, name)


def log_level(levels=None):
    """Sets levels ("debug", or "info,wal=trace,sql=off") and returns the level of every subsystem."""
    return json.loads(_log(_vcol.LOG_LEVELS, levels=levels))


def log_limits(max_age_days=None, max_files=None, max_total_bytes=None, max_file_bytes=None, compress_after_days=None):
    """How much the log files may hold; -1: no limit. What is not given stays as it is."""
    _log(_vcol.LOG_LIMITS, max_age_days=max_age_days, max_files=max_files, max_total_bytes=max_total_bytes, max_file_bytes=max_file_bytes, compress_after_days=compress_after_days)


def log_output(to, **options):
    """One more output of a running log: "console" (stdout=), "dir" (dir=), "syslog", "socket" (host=, port=, tcp=) or "database" (path=, documents=); with level= and format=."""
    _log(_vcol.LOG_OUTPUT, to=to, **options)


def log_remove(name):
    """Takes an output away: "console", "file", "syslog", "socket", "database", "python"."""
    _log(_vcol.LOG_REMOVE, name=name)


def log_metrics(text=False):
    """What the library did and how long it took, as a dict or as a table for people."""
    out = _log(_vcol.LOG_METRICS, text=bool(text))
    return out if text else json.loads(out)


def audit_start(path, key=None, password=None, actor=None):
    """From now on every change, signature, encryption and export of this process is written to path, on the disk before the call returns. key: a private key (keygen)
    for signed marks. A fork has to start its own."""
    _log(_vcol.LOG_AUDIT_START, path=str(path), key=key, password=password, actor=actor)


def audit_stop():
    """Signs and closes the audit trail; an error if events are missing in it."""
    _log(_vcol.LOG_AUDIT_STOP)


def audit_event(action, resource=None, actor=None, outcome="ok", **meta):
    """An event of the program itself. An error means that it is not on the disk."""
    _log(_vcol.LOG_AUDIT_EVENT, action=action, resource=resource, actor=actor, outcome=outcome, meta=meta or None)


def audit_sign():
    """Signs now and returns the newest mark. Keep it on another machine: it proves that nothing was cut off behind it."""
    return _log(_vcol.LOG_AUDIT_SIGN)


def audit_verify(path, keys=()):
    """Checks an audit file -> dict; good says whether the chain is whole. keys: files with public keys for the marks."""
    return json.loads(_log(_vcol.LOG_AUDIT_VERIFY, path=str(path), keys=list(keys)))


def crash_to(path=None):
    """A report when the process crashes: into a file, or to stderr. With faulthandler, whichever was started last writes first, then the other one."""
    _log(_vcol.LOG_CRASH_ON, path=path if path is None else str(path))


def crash_off():
    _log(_vcol.LOG_CRASH_OFF)


# ---- the workers of the library: whole tasks in its own threads, without the lock of the interpreter. Options and results: vcol/src/backend/workers/workport.h

class Work(concurrent.futures.Future):
    """A task that work() started: result(), done(), add_done_callback() as every Future, and `await task`. cancel(): only one that has not begun is never done."""

    task = 0

    def cancel(self):
        if self.done():
            return self.cancelled()
        try:
            return json.loads(_vcol.work(_vcol.WORK_CANCEL, json.dumps({"task": self.task})))["cancelled"]
        except VcolError:  # its result is on the way
            return False

    def __await__(self):
        import asyncio
        return asyncio.wrap_future(self).__await__()


_works, _works_lock, _works_thread, _works_end = {}, threading.Lock(), None, False


def _works_begin():
    """Tasks are done before the interpreter ends: they may need it."""
    global _works_end
    if not _works_end:
        _works_end = True
        atexit.register(_vcol.work_end)


def _works_forked():
    global _works, _works_lock, _works_thread
    _works, _works_lock, _works_thread = {}, threading.Lock(), None


if hasattr(os, "register_at_fork"):
    os.register_at_fork(after_in_child=_works_forked)


def _works_next():
    """One thread takes the results of all tasks and gives each to its Future. It ends when there is none left."""
    global _works_thread
    while True:
        r = json.loads(_vcol.work(_vcol.WORK_NEXT, None))
        with _works_lock:
            f = _works.pop(r["task"], None) if "task" in r else None
            if "task" not in r and not _works:
                _works_thread = None
                return
        if f is None:
            continue
        if r["ok"]:
            f.set_result(r["result"])
        elif r["name"] == "cancelled":
            concurrent.futures.Future.cancel(f)
            f.set_running_or_notify_cancel()
        else:
            e = VcolError(r["error"])
            e.code = r["code"]
            f.set_exception(e)


def work(op, path=None, **options):
    """Starts a task and returns at once with a Work: work("append", "sales.vcol", rows=[{"id": 7}]).result(), or `await work("sql", "shop.vcol", sql="SELECT ..")`.

    op: sql, doc, read, count, stat, versions, check, verify, digest, write, append, upsert, delete, drop_columns, rename_column, compact, clean, restore, drop_versions,
    fec_add, fec_repair, sign, check_sign, copy, backup, import, export, archive (do="pack", .. as in tools/archive/archive.h), family (versions and branches beside a file: do="commit", .. as in tools/version/version.h). A word that Python keeps for itself takes a _ behind it: from_="new.csv".
    order="stack": the newest first; priority=-8 .. 7; first=True: before all others. Changes of one file are done in the order in which they were started.
    VcolError with the code of "busy": too much is waiting; try again later."""
    global _works_thread
    o = {k.rstrip("_"): v for k, v in options.items() if v is not None}
    o.update(op=op, next=True)
    if path is not None:
        o["path"] = os.fspath(path)
    f = Work()
    text = json.dumps(o)
    _works_begin()
    with _works_lock:
        f.task = json.loads(_vcol.work(_vcol.WORK_START, text))["task"]
        _works[f.task] = f
        if _works_thread is None:
            _works_thread = threading.Thread(target=_works_next, name="vcol work", daemon=True)
            _works_thread.start()
    return f


def _own(x):
    """x as it is now: a copy of what the program could change while the task waits. Other objects than these are passed as they are."""
    if type(x) is dict:
        return {k: _own(v) for k, v in x.items()}
    if type(x) in (list, tuple):
        return type(x)(_own(v) for v in x)
    if isinstance(x, (bytearray, memoryview)):
        return bytes(x)
    of = type(x).__module__.partition(".")[0]
    if of in ("numpy", "pandas") and hasattr(x, "copy"):
        return x.copy()
    if of == "torch" and hasattr(x, "clone"):
        return x.detach().clone()
    if of == "polars" and hasattr(x, "clone"):
        return x.clone()
    return x


def _size(x):
    """About how many bytes x holds, for the limit of what may wait in memory."""
    if isinstance(x, dict):
        return sum(_size(v) for v in x.values())
    if isinstance(x, (list, tuple)):
        return 8 * len(x) + sum(_size(v) for v in x[:1000]) * max(len(x), 1) // max(min(len(x), 1000), 1)
    if isinstance(x, (bytes, bytearray, str)):
        return len(x)
    if hasattr(x, "estimated_size"):  # polars
        return int(x.estimated_size())
    n = getattr(x, "nbytes", None)
    if n is None and callable(getattr(x, "memory_usage", None)):  # pandas
        n = x.memory_usage()
        n = n.sum() if hasattr(n, "sum") else n
    return int(n) if isinstance(n, int) or hasattr(n, "__int__") else 0


def blocks(command, path=None):
    """What a frontend like a spreadsheet asks for: formulas, filters, sorting, groups, pivots, lookups and the data of charts, over a table of any size. The file is only read; {"do": "excel", .., "formats": [..], "to": "new.xlsx"} writes the rows with their conditional formats into a new Excel file.

    blocks({"do": "run", "steps": [{"do": "filter", "where": {"column": "Amount", "is": "greater", "value": 100}}, {"do": "formula", "name": "Tax", "formula": "=ROUND([Amount]*0.2, 2)"}]}, "sales.vcol")
    blocks({"do": "seek", "parameters": {"rate": 0.05}, "steps": [..], "change": "rate", "of": {"column": "Total"}, "goal": 1000}, ..): the value of a parameter for which a result becomes the goal;
    {"do": "whatif", ..}: the results for many values; "formats": [..]: conditional formats; "sheet": "north": a view that was saved with Db.sheet().
    blocks({"do": "catalog"}): all functions, steps, conditions, aggregates and charts with their options. Commands and answers: vcol/src/backend/utils/blocks/blocks.h.
    It waits for the answer; work("blocks", path, command=..) does not."""
    return work("blocks", path, command=command).result()


def dataset(path, do="list", **options):
    """What people say about the data of a file: descriptions of its tables, summaries, inputs, sheets and pages. They lie beside it in NAME.dvcol; nothing in them runs.

    dataset("shop.vcol", check=True): {"revision", "objects": [..], "missing": [..], "problems": [..]}; ("get", number=4); ("uses", number=4): who names it.
    dataset("shop.vcol", "save", revision=0, objects=[{"number": 0, "kind": "summary", "name": "revenue", "text": {"table": "sales", "formula": "=SUM([price]*[amount])"}}]): revision is that of the
    list; when somebody was faster it is an error, and nothing is written. ("drop", revision=.., numbers=[4], anyway=True); ("rename", revision=.., number=4, to="income"), also in all that name it.
    Commands and answers: vcol/src/backend/utils/dataset/dataset.h. It waits; work("dataset", path, command=..) does not."""
    return work("dataset", path, command={"do": do, **options}).result()


def config(path, do="list", **options):
    """What lies in the Config.vcol of a folder, the one file that holds what belongs to its data: programs, pages, histories, lookup files, signatures. path: the folder or a file in it.

    config("data"); config("data", "check"); config("data", "out", name="shop.qvcol", to="copy.qvcol"); "take", "drop" (name), "tidy". Answers: vcol/src/backend/utils/config/config.h. It waits."""
    return work("config", path, command={"do": do, **options}).result()


def identity(path, do="show"):
    """Which file it is, whatever it is called: {"path", "kind", "uid", "of", "member"}. identity("copy.vcol", "new"): one of two copies made by hand becomes a file of its own.
    Answers: vcol/src/backend/utils/identity/identity.h. It waits."""
    return work("identity", command={"do": do, "path": path}).result()


def filelog(path, do="list", **options):
    """What was done with a file and how that went, kept beside it. A file has none until it is switched on.

    filelog("a.vcol", "on"); ("off"); ("state"); ("discard"); filelog("a.vcol", level="warning", limit=20): {"records": [..], "whole"}, the newest first.
    Options and answers: vcol/src/backend/utils/filelog/filelog.h. It waits."""
    return work("filelog", command={"do": do, "path": path, **options}).result()


def descriptions(path, do="list", **options):
    """What people say about an archive, about versions and branches, or about a file system: titles, tags, views, searches. of: "archive", "versions" or "files"; left out: what the file is.

    descriptions("backup.vcol", check=True); ("get", number=2); ("save", revision=0, objects=[{"kind": "entry", "name": "plan.txt", "text": {"title": "The plan"}}]); ("drop", revision=1, numbers=[1]).
    Commands and answers: vcol/src/backend/utils/notes/notes.h. It waits."""
    return work("descriptions", command={"do": do, "path": path, **options}).result()


def package(do, **options):
    """NAME.pkg.vcol: data and all that belongs to them as one file, to send or keep. Nothing in it runs.

    package("pack", what=["shop.vcol"], to="shop.pkg.vcol", part=2 << 30, logs=True); package("list", path="shop.pkg.vcol"); ("check", path=..); ("unpack", path=.., to="folder"); ("join", ..).
    Answers: vcol/src/backend/utils/package/package.h. It waits."""
    return work("package", command={"do": do, **options}).result()


def nested(do, path=None, place=None, **options):
    """A Vcol file that lies in another one: in a cell of a column of the type vcol, in an archive, a file system or a package.

    nested("info", "big.vcol", "files.data[7]"): use, bytes, tables; ("verify", "big.vcol"): it and all files in it; ("open", ..)["name"]: a name that everything that reads takes in this process,
    until ("close", name=..). Places can stand behind each other: "2026/sales.vcol::notes.file[3]". Answers: vcol/src/backend/utils/nested/nested.h. It waits."""
    ask = {"do": do, "path": path, "place": place, **options}
    return work("nested", command={k: v for k, v in ask.items() if v is not None}).result()


def autosave(path=None, do=None, after=None, every=None):
    """When changes that wait in memory are saved: where a file system is mounted, and in the app. path: a file; without it the default for all that have no times of their own.

    autosave("shop.vcol"): how it is; autosave("shop.vcol", "on"), "off", "reset" (the default again); autosave("shop.vcol", after=5, every=120): seconds, 0 switches this one off, one second is the least.
    -> {"on", "after_ms", "every_ms", "own", "kept": "file" (they go with the file), "account" or "default", "path"}. An open transaction is never committed by it. See vcol/src/backend/utils/autosave/autosave.h. It waits."""
    ms = {k: int(round(v * 1000)) for k, v in (("after_ms", after), ("every_ms", every)) if v is not None}
    ask = {"do": do or ("set" if ms else "show"), **({} if path is None else {"path": os.fspath(path)}), **ms}
    return work("autosave", command=ask).result()


def _said(do, path, options):
    ask = {"do": do, "path": None if path is None else os.fspath(path), **{k.rstrip("_"): v for k, v in options.items()}}
    return {k: v for k, v in ask.items() if v is not None}


def view(do, path=None, **options):
    """Files that are no tables, to look at and to change: Markdown with formulas, the bytes of any file, texts of any size, Word and PDF files.

    v = view("open", "notes.md", change=True)["view"]: a number; view("ask", view=v, ask={"do": "html"}); ("ask", view=v, ask={"do": "save"}); ("close", view=v), with drop=True also when something is not saved.
    ("kind", "report.pdf"): which viewer fits; ("list"): what is open. A file in a .vcol: place="2026/notes.md" or "files.data[7]". kind= takes another viewer, as_= an encoding, new=True makes a file.
    What each viewer can be asked: md/md.h, hex/hex.h, text/text.h, docx/docx.h, pdf/pdf.h in vcol/src/backend/utils/viewers. Nothing in such a file runs. It waits."""
    return work("view", command=_said(do, path, options)).result()


def link(do, path=None, **options):
    """Files in a .vcol, opened in other programs of this computer, and brought back when they were changed there.

    link("apps", name="plan.psd"): the programs for it; link("open", app=ID, archive="backup.vcol", entry="2026/plan.psd", edit=True)["id"]; also file=, column=, row= for a cell and disk=, entry= for a file system;
    ("list"), ("state", id=..), ("take", id=..): what was saved goes back into the .vcol; ("close", id=..). See vcol/src/backend/utils/viewers/linker.h. It waits."""
    return work("link", command=_said(do, path, options)).result()


def office(do, path=None, **options):
    """Documents, tables, slides and drawings that Vcol does not read itself, through a LibreOffice that the user has installed and switched on.

    office("state"); office("on"); office("convert", "old.doc", out="new.pdf"); office("kinds"); office("off"). See vcol/src/backend/utils/viewers/external/libreoffice/libreoffice.h. It waits."""
    return work("office", command=_said(do, path, options)).result()


def ffmpeg(do, path=None, **options):
    """Films and sounds in formats that Vcol does not read itself, through an ffmpeg that the user has installed and switched on: like office(). See vcol/src/backend/utils/viewers/external/ffmpeg/ffmpeg.h. It waits."""
    return work("ffmpeg", command=_said(do, path, options)).result()


def search(do, **options):
    """Patterns in texts, files, archives, file systems, tables and their versions. search("find", pattern="err(or)?", path="server.log"); in place of path: archive, disk, table, or on for a text.
    do: check, find, count or replace. See vcol/src/backend/utils/viewers/regex/regex.h. It waits."""
    return work("search", command=_said(do, None, options)).result()


def seals(do, path=None, **options):
    """Seals of files: who wrote it, unchanged since, and hidden or encrypted if wanted. "keygen" (key, pub), "seal" (path, key; to, level, out), "info", "check", "unseal" (path, key), "open" (path, key): a name that everything that reads takes, "close" (seal) or "forget".

    Options and answers: vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("seal", command=_said(do, path, options)).result()


def users(do, path=None, **options):
    """The encrypted file of users: "place", "init", "list", "add", "set", "remove", "check" (user, password), "rekey", "providers", "provider", "remove_provider", "protect", "unprotect" (path) and "unlock" (path); all but place with key.

    Options and answers: vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("users", command=_said(do, path, options)).result()


def replica(do, path=None, **options):
    """Live copies of a database file: "init" (path, node), "status", "wait", "promote", "leave", "serve" (path, socket) and "follow" (path, node, socket) until "stop" (replica), "list".

    Options and answers: vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("replica", command=_said(do, path, options)).result()


def folder(do, path=None, **options):
    """A folder of files as one table with its states: "list", "read", "add", "remove", "compact", "vacuum"; "files" below folders such as day=2026-12-30, and "name" for such a folder.

    Options and answers: vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("folder", command=_said(do, path, options)).result()


def mount(do, path=None, **options):
    """The file system in a .vcol file as a folder of this computer: "open" (path, at), "close" (mount or at), "list".

    Options and answers: vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("mount", command=_said(do, path, options)).result()


def lease(do, path=None, **options):
    """A lock that runs out by itself: "take" (path, ms), "renew", "check", "drop" (lease).

    Options and answers: vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("lease", command=_said(do, path, options)).result()


def channel(do, path=None, **options):
    """Values from task to task, first in, first out: "new" (size), "send" (channel, value, ms), "receive" (channel, ms), "close", "free".

    Options and answers: vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("channel", command=_said(do, path, options)).result()


def tidy(path, rules, apply=False, **options):
    """Files by their age: path, rules [{files, days, then: "remove", "move" (to), "compact" or "tell"}]; only with apply something is changed. Files of a dataset or of a set are never touched.

    tidy("logs", [{"files": "*.vcol", "days": 30, "then": "move", "to": "old"}]). See vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("tidy", command={"path": os.fspath(path), "rules": rules, "apply": bool(apply), **options}).result()


def nodes(do, path=None, **options):
    """Parts of one tree or graph of a table, without reading its whole column: "tree", "children", "subtree", "values", "graph", "near", "touching"; path, column, row, node.

    Options and answers: vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("nodes", command=_said(do, path, options)).result()


def far(do, **options):
    """A file on another computer, read there in place: "open" (address, key, server, path) gives a name that everything that reads takes, until "close" (far).

    f = far("open", address="host", key="me.key", server="server.pub", path="sales.vcol"); VColio(f["name"]); far("close", far=f["far"]). See vcol/src/backend/porting/tools/connect/connect.h. It waits."""
    return work("net", do=do, **options).result()


def machine(do, path=None, **options):
    """A state machine in a cell, what its definition says; nothing is run: "next" (path, column, row, state; event, value or waited_ms) or "doubts".

    Options and answers: vcol/src/backend/porting/tools/connect/parts.h. It waits."""
    return work("machine", command=_said(do, path, options)).result()


def graphs(do, path=None, **options):
    """Trees and graphs of other programs: "in" (from, path), "out" (path, to), "of" (edges, nodes, path): a graph from tables, "tree" (parents, path). Nothing in such a file is run.

    Options and answers: vcol/src/backend/porting/tools/connect/parts.h. It waits."""
    return work("graphs", command=_said(do, path, options)).result()


def about(do, path=None, **options):
    """About a table or a file: "schema", "personal", "compare" (with), "check" (schema), "advice", "note", "set_note", "undo", "split" (to, rows), "domain", "phone", "yaml", "keygen" (key, pub), "crash" (to), "crash_off".

    Options and answers: vcol/src/backend/porting/tools/connect/parts.h. It waits."""
    return work("about", command=_said(do, path, options)).result()


def files(do, path=None, **options):
    """Many files at the same time: "check", "verify", "digest" or "count"; paths, or path (a folder) with pattern.

    Options and answers: vcol/src/backend/porting/tools/connect/parts.h. It waits."""
    return work("files", command=_said(do, path, options)).result()


def addon(do, path=None, **options):
    """The add-ons that the user has: "list", "table", "test", "off", "remove" (name) or "run" (name, operation, path). Only the program vcol takes one in or switches it on.

    Options and answers: vcol/src/backend/porting/tools/connect/parts.h. It waits."""
    return work("addon", command=_said(do, path, options)).result()


def excel(do, path=None, **options):
    """Workbooks of Excel. excel("sheets", from_="book.xlsx"): its sheets. excel("import", "shop.vcol", from_="book.xlsx", every=True): every sheet a table of a database file, with plain=True of a plain file;
    else sheet=, table=, database=, no_names=. excel("export", "shop.vcol", to="book.xlsx"): every table a sheet; else tables=[..], columns=[..], count=, database=, cut=, replace=True.
    It waits; work("excel", path, do=..) does not."""
    return work("excel", path, do=do, **options).result()


def partitions(do, path, table=None, **options):
    """Tables cut into many files, by rows, by columns or both. path: the lookup file of the set, NAME.ptn.lku; the files are beside it, each a whole .vcol file.

    partitions("write", "sales.ptn.lku", "orders", from_="orders.vcol", split={"by": "rows", "rows": 1_000_000}); split also {"by": "value", "column": "day", "unit": "month"},
    {"by": "hash", "column": "id", "files": 8}, {"by": "shuffle", "files": 8}, {"by": "sizes", "sizes": [..]}; column_sets=[["id", "name"], ["photo"]].
    partitions("append", .., rows=[{..}]), ("update", .., start=ID, rows=[{..}]), ("delete", .., ids=[..]), ("read", .., start=, count=, columns=[..]) or ids=[..], ("export", .., to="all.vcol"),
    ("where", .., ids=[..]), ("list", path), ("pack", path, files=["a.vcol", ..]): all tables of these files together in one file of the set; and create, limits, clean, rebuild. Options and answers: vcol/src/backend/utils/partitions/sets.h.
    It waits; work("partitions", path, do=..) does not."""
    return work("partitions", path, do=do, table=table, **options).result()


def tables(path, do="list", table=None, **options):
    """The tables of one plain file. tables("all.vcol"): [{"name", "id", "rows"}, ..]; a file with one table that has no name inside says that of the file.

    tables("all.vcol", "add", "new", rows=[{..}]) or from_="new.csv"; ("drop", "old"); ("rename", "old", to="new"); ("pack", files=["a.vcol", {"path": "b.vcol", "name": "x"}]), with
    append=True into a file that is there; ("unpack", to="folder"). Options and answers: vcol/src/backend/db/tables.h. It waits; work("tables", path, do=..) does not.
    A table is read and changed like a file, under its address: VColio(table_address("all.vcol", "orders"))."""
    got = work("tables", path, do=do, table=table, **options).result()
    return got["tables"] if do == "list" else got


def history(path, do="list", **options):
    """What was done to a file, kept beside it in NAME.vcol.hist. A file has none until it is switched on.

    history("a.vcol", "on", most=1000): keep at most 1000 entries (0: no limit); ("off"): the entries stay, nothing new is written; ("state").
    history("a.vcol", table="orders", kind="delete", who="ann", from_="2026-12-01", to=.., skip=0, limit=100): {"entries": [..], "more"}, the newest first.
    Options and answers: vcol/src/backend/utils/history/history.h. It waits; work("history", path, do=..) does not."""
    return work("history", path, do=do, **options).result()


def table_address(path, table, database="main"):
    """The path under which every function for files finds one table of a file with several, or of a database file."""
    return _vcol.table_address(path, database, table)


def write_tables(path, tables, **options):
    """Writes one plain file with several tables: {"orders": {column: values, ..}, "customers": {..}}, all of them or none. options: as in VColio.create."""
    _vcol.write_tables(path, tables, options or None)


def submit(fn, /, *args, work=None, **kwargs):
    """Any call as a task, with DataFrames and arrays as they are: submit(table.append, df).result(), or `await submit(..)`. It returns at once with a Work.

    The arguments are copied before (dicts, lists, bytearray, numpy, pandas, polars, torch), so they may be changed at once. Calls on one object are done in the order in which they
    were started; use the object itself again when they are done. work: {"copy": False} for large data that stays as it is, "path" for the order of all tasks of one file,
    "order", "priority", "first" as in work(). VcolError "busy": too much is waiting; try again later. fn runs with the lock of the interpreter, which the calls of this library give up while they work."""
    o = dict(work or {})
    if o.pop("copy", True):
        args, kwargs = _own(args), _own(kwargs)
        o["bytes"] = _size(args) + _size(kwargs)
    of = getattr(fn, "__self__", None)
    if "path" in o:
        o["path"] = os.fspath(o["path"])
    elif of is not None and not isinstance(of, (type, types.ModuleType)):
        o["handle"] = id(of)
    f, got = Work(), []

    def run():
        try:
            got.append((fn(*args, **kwargs), None))
        except BaseException as e:  # it belongs to whoever asks for the result
            got.append((None, e))

    def over(code):
        if not got:
            concurrent.futures.Future.cancel(f)
            f.set_running_or_notify_cancel()
        elif got[0][1] is not None:
            f.set_exception(got[0][1])
        else:
            f.set_result(got[0][0])

    _works_begin()
    f.task = json.loads(_vcol.work_submit(json.dumps(o), run, over))["task"]
    return f


class _Later:
    """The methods of an object as tasks: table.later.append(df) is submit(table.append, df)."""

    def __init__(self, of):
        self._of = of

    def __getattr__(self, name):
        fn = getattr(self._of, name)
        return lambda *args, **kwargs: submit(fn, *args, **kwargs)


def work_state():
    """How many threads and tasks there are, and how many may run now: that follows the processors, the memory and the graphics card that others leave free."""
    return json.loads(_vcol.work(_vcol.WORK_STATE, None))


def work_limits(calculate=0, wait=0, bytes=0, end_ms=-1):
    """The most that is taken, whatever is free. 0: as measured. end_ms: how long the end of the program waits for tasks, -1: as long as it takes."""
    _vcol.work(_vcol.WORK_LIMITS, json.dumps({"calculate": calculate, "wait": wait, "bytes": bytes, "end_ms": end_ms}))


def work_drain(timeout=None):
    """Waits until everything that was started is done -> how many tasks are left when the time is over."""
    return json.loads(_vcol.work(_vcol.WORK_DRAIN, json.dumps({"ms": -1 if timeout is None else int(timeout * 1000)})))["left"]


# ---- a whole folder as one file, read and changed while it stays packed. Options and results: vcol/src/backend/porting/tools/archive/archive.h

def _archive(do, data=None, **options):
    o = {k.rstrip("_"): v for k, v in options.items() if v is not None}
    o["do"] = do
    return _vcol.archive(json.dumps(o), data)


def _archive_json(do, data=None, **options):
    out = _archive(do, data, **options)
    return json.loads(out) if out else None


class Archive:
    """An archive: a folder as one file.

        Archive.pack("docs", "docs.vcol")
        with Archive("docs.vcol", write=True) as a:
            a.read("notes/plan.md")                       # only what it needs is unpacked
            a.put("notes/new.md", b"text")

    From somebody else: Archive(path, untrusted=True) reads it in a process that is locked in (box_program); it cannot be changed then. seal_keys (a list of files NAME.pub), seal_password,
    need_seal, min_seal: who must have sealed it.

    Reports are dicts; report["notes"] names files with which something went wrong while the rest was done. Calls of several threads on one Archive wait for each other."""

    _handle = 0

    def __init__(self, path, write=False, **options):
        self.path = os.fspath(path)
        self._handle = _archive_json("open", path=self.path, write=bool(write), **options)["handle"]

    @staticmethod
    def pack(folder, path, **options):
        """Packs a folder into a new file. options: owners, xattr, sha256, keep_packed, lepton (JPEG files a fifth smaller, slower to unpack), cores, group, threads. Every file comes back byte for byte; that is proved before the file is there."""
        return _archive_json("pack", from_=os.fspath(folder), path=os.fspath(path), **options)

    @staticmethod
    def repack(path, to=None, **options):
        """As small as a new one, in its place or into the file `to`. Nobody may have it open."""
        _archive("repack", path=os.fspath(path), to=None if to is None else os.fspath(to), **options)

    @staticmethod
    def is_archive(path):
        return _archive_json("is", path=os.fspath(path))

    def _call(self, do, data=None, **options):
        if not self._handle:
            raise ValueError("the archive is closed")
        return _archive_json(do, data, handle=self._handle, **options)

    def list(self, name="", depth=0, most=None):
        """What is in the folder name. depth 0: everything below it, 1: only what is right in it."""
        return self._call("list", name=name, depth=depth, most=most)

    def stat(self, name):
        return self._call("stat", name=name)

    def find(self, pattern, most=None):
        """Names that fit: * stays in one folder, ** does not."""
        return self._call("find", pattern=pattern, most=most)

    def grep(self, text, name=None, nocase=False, binary=False, most=None):
        """The lines that hold text, in all files below name."""
        return self._call("grep", text=text, name=name, nocase=nocase, binary=binary, most=most)

    def read(self, name, start=0, count=None):
        """The bytes of a file, or some of them."""
        if not self._handle:
            raise ValueError("the archive is closed")
        return _archive("read", handle=self._handle, name=name, start=start, count=count)

    def put(self, name, data=None, from_=None, **options):
        """Adds or replaces a file: data (bytes or str), or from_: a file or folder on the disk. options: mode, mtime_ms, only_if (the "content" it must have now, 0: it must not be there)."""
        if (data is None) == (from_ is None):
            raise ValueError("data or from_, one of them")
        if isinstance(data, str):
            data = data.encode()
        return self._call("put", data, name=name, from_=None if from_ is None else os.fspath(from_), **options)

    def put_all(self, items, **options):
        """Several at once, all or nothing: dicts with name, and from, text or data64."""
        return self._call("put", items=[{k.rstrip("_"): v for k, v in x.items()} for x in items], **options)

    def remove(self, *names):
        """Files, and folders with all in them."""
        return self._call("remove", names=[*names])

    def move(self, old, new):
        self._call("move", from_=old, to=new)

    def unpack(self, folder, names=None, **options):
        """names, or everything, into a folder. options: replace, links_out, restore, setuid, flat."""
        return self._call("unpack", to=os.fspath(folder), names=[names] if isinstance(names, str) else names if names is None else [*names], **options)

    def info(self):
        return self._call("info")

    def test(self):
        """Every byte; damaged files are in the notes."""
        return self._call("test")

    def clean(self):
        """The bytes of removed files leave the archive now."""
        return self._call("clean")

    def refresh(self):
        """The newest state from now on -> True: it is another one."""
        return self._call("refresh")

    @contextlib.contextmanager
    def change(self):
        """with a.change(): all changes inside are one, all or nothing. VcolError "conflict": somebody changed the same files: begin again."""
        self._call("begin")
        try:
            yield self
            self._call("commit")
        except BaseException:
            with contextlib.suppress(VcolError):
                self._call("rollback")
            raise

    def close(self):
        """Removed bytes leave the file now at the latest."""
        h, self._handle = self._handle, 0
        if h:
            _archive("close", handle=h)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def __del__(self):
        try:
            self.close()
        except Exception:  # the interpreter may be ending
            pass


# ---- versions and branches of a dataset, beside its file; what may be done with a file. Options and results: vcol/src/backend/porting/tools/version/version.h

class Versions:
    """The versions of a table, a database file or a set of partition files, as branches: sales.ver.lku and the folder sales.versions stand beside sales.vcol.

        v = vcol.Versions.init("sales.vcol")                  # once; later vcol.Versions("sales.vcol")
        v.branch("dev")
        v.table("dev").append({"id": [7], "price": [12.5]})   # an ordinary table, to read and to change
        v.commit("new price", branch="dev")
        r = v.merge("dev", into="main")
        if r["waits"]:
            for c in v.conflicts("main")["conflicts"]:
                print(c["table"], c["row"], c["column"], c["before"], c["ours"], c["theirs"])
            v.resolve(branch="main", all=True, take="theirs")
            v.finish("main")
        vcol.VColio("sales.vcol@dev~1").read_dict()           # any version is read like a file

    A version is its number or a name: "dev" (the newest of a branch), a label, "dev~2" (two before), "" (the newest of the open branch). These versions have nothing to do with those inside
    one file (VColio.versions). Nothing stays open between calls."""

    def __init__(self, path):
        self.path = os.fspath(path)

    @classmethod
    def init(cls, path, **options):
        """Makes version 1 of what is there now. options: branch (name of the first branch), author, note, most_diffs, most_percent, ecc."""
        v = cls(path)
        v._call("init", **options)
        return v

    @staticmethod
    def exist(path):
        return json.loads(_vcol.family(json.dumps({"do": "is", "path": os.fspath(path)})))

    def _call(self, do, **options):
        o = {k.rstrip("_"): v for k, v in options.items() if v is not None}
        o.update(do=do, path=self.path)
        out = _vcol.family(json.dumps(o))
        return json.loads(out) if out else None

    # ---- reading
    def find(self, version=""):
        """The number of a version."""
        return self._call("find", version=version)["version"]

    def tables(self, version=""):
        return self._call("tables", version=version)

    def read(self, version="", table=None, database=None):
        """A table of a version, to read; None: it has no rows."""
        a = self._call("address", version=version, table=table, database=database)["address"]
        return None if a is None else VColio(a)

    def file(self, version=""):
        """-> {"path", "temporary"}: a complete ordinary file, for other programs. temporary: remove it after use."""
        return self._call("file", version=version)

    def export(self, path, version="", replace=False):
        self._call("export", to=os.fspath(path), version=version, replace=replace)

    def status(self, branch=None):
        return self._call("status", branch=branch)

    def log(self, version="", most=None, all=False, table=None):
        """Versions, newest first. all: both parents of merges too; table: only those that changed it."""
        return self._call("log", version=version, most=most, all=all, table=table)

    def show(self, version=""):
        return self._call("show", version=version)

    def diff(self, from_, to=None, work=None, table=None, database=None, rows=False, most=None):
        """From one version to another, or to the working file of the branch work ("": the open one). rows: which ones, too."""
        return self._call("diff", from_=from_, to=to, work=work, table=table, database=database, rows=rows, most=most)

    def who(self, table, column, row, version="", database=None):
        """The version that changed this cell last."""
        return self._call("who", table=table, column=column, row=row, version=version, database=database)

    def verify(self, version=None):
        return self._call("verify", version=version)

    # ---- changes
    def work(self, branch=None):
        """The path of the working file of a branch: an ordinary file."""
        return self._call("work", branch=branch)["path"]

    def table(self, branch=None, database=None, table=None):
        """The working file of a branch, or a table in it, to read and to change; commit makes a version of it."""
        path = self.work(branch)
        return VColio(path) if table is None else VColio("\x1f".join([str(path), database or "main", table]))

    def commit(self, note=None, branch=None, author=None, complete=False, checkpoint=False):
        """-> {"version", "changed"}; changed False: there was nothing to keep, and version is the newest one."""
        return self._call("commit", note=note, branch=branch, author=author, complete=complete, checkpoint=checkpoint)

    def discard(self, branch=None, table=None, database=None):
        """The working file, or one table in it, is as the newest version again."""
        self._call("discard", branch=branch, table=table, database=database)

    # ---- branches, labels
    def branches(self):
        return self._call("branches")

    def branch(self, name, from_=None):
        """A new branch: one line in a file, whatever the size of the data."""
        self._call("branch", name=name, from_=from_)

    def rename(self, name, to):
        self._call("rename", name=name, to=to)

    def delete(self, name, force=False):
        self._call("delete", name=name, force=force)

    def protect(self, name, on=True):
        """Such a branch only takes merges."""
        self._call("protect" if on else "unprotect", name=name)

    def close(self, name, on=True):
        self._call("close" if on else "reopen", name=name)

    def switch(self, name):
        """The branch that is meant when none is named."""
        self._call("switch", name=name)

    def reset(self, name, to, force=False):
        self._call("reset", name=name, from_=to, force=force)

    def labels(self):
        return self._call("labels")

    def label(self, name, version=""):
        """version None: the label goes."""
        self._call("unlabel" if version is None else "label", name=name, version=version)

    def keep(self, version, on=True):
        """clean never takes it."""
        self._call("keep", version=version, on=on)

    def limits(self, most_diffs=None, most_percent=None):
        self._call("limits", most_diffs=most_diffs, most_percent=most_percent)

    # ---- bringing together. options: note, author, prefer ("ask", "ours", "theirs"), dry, force. -> {"version", "waits", "conflicts", ..}; waits: conflicts(), resolve(), then finish() or stop()
    def merge(self, version, into=None, **options):
        return self._call("merge", version=version, into=into, **options)

    def rebase(self, into=None, onto=None, **options):
        """The versions of the branch into, again on top of onto."""
        return self._call("rebase", into=into, onto=onto, **options)

    def pick(self, version, into=None, **options):
        """The change of one version, here too."""
        return self._call("pick", version=version, into=into, **options)

    def revert(self, version, into=None, **options):
        """The change of one version, taken back."""
        return self._call("revert", version=version, into=into, **options)

    def squash(self, version, into=None, **options):
        """From version on to the newest: one."""
        return self._call("squash", version=version, into=into, **options)

    def conflicts(self, branch=None):
        return self._call("conflicts", branch=branch)

    def resolve(self, take=None, value=None, branch=None, all=False, n=None, table=None, column=None, row=None, database=None):
        """take: "ours" or "theirs", or a value (as text) for all, number n, or those of a table, a column, a row -> how many are left."""
        return self._call("resolve", take=take, value=value, branch=branch, all=all, n=n, table=table, column=column, row=row, database=database)["left"]

    def finish(self, branch=None):
        return self._call("finish", branch=branch)

    def stop(self, branch=None):
        """The branch is as it was."""
        self._call("stop", branch=branch)

    def stash(self, note=None, branch=None):
        """Changes that are not committed are put aside."""
        return self._call("stash", note=note, branch=branch)

    def stashes(self):
        return self._call("stashes")["details"] or []

    def unstash(self, name=None, branch=None):
        return self._call("unstash", name=name, branch=branch)

    def unstash_drop(self, name=None):
        self._call("unstash_drop", name=name)

    # ---- care
    def clean(self, days=None, dry=False, deep=False):
        """Versions that nothing reaches go when they are older than days (30)."""
        return self._call("clean", days=days, dry=dry, deep=deep)

    def complete(self, version):
        self._call("complete", version=version)

    def purge(self, where, any=False, table=None, database=None):
        """Rows that pass the tests [(column, op, value), ..] leave EVERY version and working file; such versions get new numbers. op: = != < <= > >= ^= between null notnull."""
        return self._call("purge", where=[list(t) for t in where], any=any, table=table, database=database)

    @classmethod
    def rebuild(cls, path):
        """The lookup file is lost or damaged: made again from the version files."""
        v = cls(path)
        v._call("rebuild")
        return v


def permissions(path):
    """-> {"permissions": "rwac-uvp", "name", "bits", "versions_inside", "signed", "sealed", "files", "differ"}. They keep programs from mistakes, not people from the file."""
    return json.loads(_vcol.perms(json.dumps({"do": "get", "path": os.fspath(path)})))


def set_permissions(path, to=None, allow=None, deny=None, versions_inside=None, drop_versions=False, now=False, unsign=False):
    """to: "all", "readonly", "append-only", "no-delete", "inbox", "locked", or letters: r read, w write, a append, c create, d delete, u update, v versions, p partitions. allow, deny: only
    these change. path: a file, or the *.ptn.lku of a set: then all its files. versions_inside False: the file keeps no versions of its own; drop_versions: those it has go. A signed file is
    refused unless unsign. now: take "write" away although deleted values are still in the file."""
    o = {"do": "set", "path": os.fspath(path), "to": to, "allow": allow, "deny": deny, "versions_inside": versions_inside, "drop_versions": drop_versions, "now": now, "unsign": unsign}
    return json.loads(_vcol.perms(json.dumps({k: v for k, v in o.items() if v is not None})))
