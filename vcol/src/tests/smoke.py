"""Minimal Python smoke test for the installed ``vcol`` package.

Used by CI, the sdist job, and cibuildwheel. Optional numpy/pandas adapters run
only when those packages import.
"""
from __future__ import annotations

import array
import io
import os
import struct
import sys
import tempfile

import vcol
from vcol import _vcol
from vcol import VColio


def _fail(msg):
    raise SystemExit("smoke: " + msg)


def _eq(got, exp, what):
    if got != exp:
        _fail("%s: got %r, expected %r" % (what, got, exp))


def _raises(fn, what):
    try:
        fn()
    except (ValueError, vcol.VcolError):
        return
    _fail("accepted: " + what)



def _pyg_same(a, b, what):
    """The same class, stores, keys in their order, types, shapes and values."""
    _eq(type(a), type(b), what)
    _eq([(x._key, list(x.keys())) for x in a.stores], [(x._key, list(x.keys())) for x in b.stores], what + ": keys")
    for x, y in zip(a.stores, b.stores):
        for k, v in x.items():
            w = y[k]
            _eq(type(v), type(w), "%s: %s" % (what, k))
            if hasattr(v, "dtype"):
                _eq((v.dtype, tuple(v.shape), v.tolist()), (w.dtype, tuple(w.shape), w.tolist()), "%s: %s" % (what, k))
            else:
                _eq(v, w, "%s: %s" % (what, k))


def _pyg(path, torch, Data, HeteroData):
    import json
    import numpy as np
    from torch_geometric.utils import to_undirected
    way = lambda v: json.loads(v.read_column("graph")[0])["directed"]
    torch.manual_seed(1)
    e = torch.randint(0, 20, (2, 60))
    data = Data(x=torch.rand(20, 5), edge_index=e, edge_attr=torch.rand(60, 3), y=torch.randint(0, 4, (20,)), pos=torch.rand(20, 3, dtype=torch.float64), train_mask=torch.rand(20) > 0.5,
                split=torch.rand(20, 10) > 0.5, w=torch.arange(60, dtype=torch.int16), half=torch.rand(20, 2).half(), thin=torch.rand(20).half(), cube=torch.rand(20, 2, 3), label=torch.tensor([1.5]), one=torch.tensor(7),
                wide=torch.rand(1, 6), flag=torch.tensor([True, False, True]), name="a graph", number=3, real=0.5, no=None, words=["n%d" % k for k in range(20)], more={"a": [1, 2.5, None]},
                none=torch.empty(20, 0), arr=np.arange(20, dtype="u2"), edge_label_index=torch.randint(0, 20, (2, 8)))
    v = VColio.from_pyg(data, path)
    _pyg_same(v.to_pyg(), data, "PyG")
    _eq(way(v), True, "PyG: edges with a direction")
    _eq(v.verify() is not False, True, "PyG: verify")
    one = to_undirected(e, num_nodes=20)
    same = (one.min(0).values * 100 + one.max(0).values).float()       # the same for both ways of an edge
    for attr, want in (None, False), (same, False), (torch.stack([same, -same], 1), False), (torch.arange(one.shape[1]), True):
        data = Data(edge_index=one, edge_attr=attr, num_nodes=20)
        v = VColio.from_pyg(data, path)
        _pyg_same(v.to_pyg(), data, "PyG both ways")
        _eq(way(v), want, "PyG: stored once")
        _eq(v.graph_arrays()["edge_ends"][0], one.shape[1] if want else int((one[0] <= one[1]).sum()), "PyG: number of edges")
    mixed = one[:, torch.randperm(one.shape[1])]
    data = Data(edge_index=mixed, num_nodes=20)
    v = VColio.from_pyg(data, path)
    _pyg_same(v.to_pyg(), data, "PyG not sorted")
    many = [Data(x=torch.rand(n, 4), edge_index=to_undirected(torch.randint(0, n, (2, m)), num_nodes=n) if m else torch.empty(2, 0, dtype=torch.long), y=torch.rand(1, 2), z=torch.arange(n)) for n, m in ((3, 2), (1, 0), (7, 9), (5, 5))]
    many.append(Data(x=torch.rand(2, 4), z=torch.arange(2)))            # no edges at all, no y
    v = VColio.from_pyg(many, path)
    back = v.to_pyg(row=None)
    _eq(len(back), 5, "PyG: a data set")
    for k, (a, b) in enumerate(zip(back, many)):
        _pyg_same(a, b, "PyG %d" % k)
        _pyg_same(v.to_pyg(row=k), b, "PyG row %d" % k)
    odd = [Data(x=torch.rand(1, 2), y=torch.rand(1, 3)), Data(x=torch.rand(4, 2), y=torch.rand(1, 3)), Data(x=torch.rand(2, 5), y=torch.rand(1, 1))]
    for a, b in zip(VColio.from_pyg(odd, path).to_pyg(row=None), odd):
        _pyg_same(a, b, "PyG: a graph of one node, and features of another number")
    v = VColio.from_pyg(many, path)
    VColio.from_pyg(many[2], path, append=True)
    _pyg_same(VColio(path).to_pyg(row=5), many[2], "PyG appended")
    h = HeteroData()
    h.title = "papers"
    h["paper"].x = torch.rand(6, 4)
    h["paper"].year = torch.arange(6)
    h["author"].x = torch.rand(3, 2)
    h["author"].name = ["a", "b", "c"]
    h["place"].num_nodes = 2
    h["author", "writes", "paper"].edge_index = torch.tensor([[0, 1, 2, 2], [5, 0, 1, 1]])
    h["author", "writes", "paper"].edge_attr = torch.rand(4, 2)
    h["paper", "cites", "paper"].edge_index = torch.tensor([[3, 1], [1, 4]])
    h["author", "knows", "author"].edge_index = torch.tensor([[0, 0, 1, 2], [1, 2, 0, 0]])
    h["author", "knows", "author"].since = torch.tensor([5, 6, 5, 6])
    h["paper", "at", "place"].edge_index = torch.empty(2, 0, dtype=torch.long)
    v = VColio.from_pyg(h, path)
    _pyg_same(v.to_pyg(), h, "PyG hetero")
    _eq(len(json.loads(v.read_column("graph")[0])["edges"]), 4 + 2 + 2, "PyG hetero: stored once")
    _pyg_same(VColio.from_pyg([h, h], path).to_pyg(row=1), h, "PyG hetero, second")
    v = VColio.create(path, {"graph": {"kind": "graph", "values": [{"nodes": [{"id": "a", "kind": "k", "size": 1}, {"id": "b", "kind": "l", "size": 2}, {"id": "c", "kind": "k"}],
                                                                    "edges": [{"source": "a", "target": "b", "w": 0.5}, {"source": "c", "target": "b", "w": 1.5}], "directed": False}]}})
    d = v.to_pyg()
    _eq((d.edge_index.tolist(), d.edge_w.tolist(), d.node_key, d["size"], d.node_type.tolist(), d.node_type_names), ([[0, 1, 1, 2], [1, 0, 2, 1]], [0.5, 0.5, 1.5, 1.5], ["a", "b", "c"], [1, 2, None], [0, 1, 0], ["k", "l"]), "another graph for PyG")
    for bad, what in ((Data(x=torch.rand(3, 2).bfloat16()), "bfloat16"), (Data(x=torch.rand(2, 2), f=float("nan")), "nan"), (Data(x=torch.rand(2, 2), t=(1, 2)), "tuple"),
                      (Data(x=torch.rand(2, 2), edge_index=torch.tensor([[0], [2]])), "a node too many"), (Data(x=torch.rand(2, 2), graph=torch.rand(3)), "a taken name"), ([], "no graph"),
                      (Data(x=torch.rand(2, 2), adj=torch.eye(2).to_sparse_csr()), "a sparse tensor"), ([Data(x=torch.rand(2, 2)), Data(x=torch.rand(2, 2).double())], "two types"), ([Data(x=torch.rand(2, 2)), h], "two classes")):
        _raises(lambda: VColio.from_pyg(bad, path), what)


def kept_names(path):
    """Config.vcol and *.pkg.vcol are no names for a file that is written, whatever writes it; the same call with another name works"""
    here = os.path.dirname(path)
    calls = [(f, a) for f in ("to_csv", "to_jsonl", "to_json", "to_tsv", "dump", "copy_to") for a in [()] if hasattr(_vcol, f)]
    for f, more in calls:
        for name in ("Config.vcol", "a.pkg.vcol"):
            to = os.path.join(here, name)
            before = open(to, "rb").read() if os.path.exists(to) else None      # Vcol's own Config.vcol may be there for other files
            try:
                getattr(_vcol, f)(path, to, *more)
            except Exception as e:
                _eq("Take another name" in str(e), True, "%s to %s says why: %s" % (f, name, e))
            else:
                _fail("%s wrote %s" % (f, name))
            _eq(open(to, "rb").read() if os.path.exists(to) else None, before, "%s left %s alone" % (f, name))
        to = os.path.join(here, "names.out")
        getattr(_vcol, f)(path, to, *more)
        os.remove(to)


def leftovers(d):
    return [x for x in os.listdir(d) if ".stream-" in x]


def nested(vcol, VColio, path):
    """trees, graphs and state machines: written as dicts, as JSON texts and as arrays, changed, read"""
    import array
    import json

    tree = [{"kind": "dir", "id": "src", "size": None, "children": [{"kind": "file", "id": "a.c", "size": 10}, {"kind": "file", "id": "b.c", "size": 2**63}]}, None, {"kind": "dir", "id": "x", "size": 1}]
    graph = [{"nodes": [{"id": 5, "w": 1.5}, {"id": 7, "w": None}], "edges": [{"source": 7, "target": 5, "tags": ["a", {"b": 1}]}], "directed": True}, None, {"nodes": [], "edges": [], "directed": True}]
    machine = [None, {"states": [{"id": "new", "start": True}, {"id": "paid", "end": True}],
                      "transitions": [{"source": "new", "target": "paid", "on": "event", "event": "pay", "guard": "enough"}],
                      "events": [{"id": "pay", "payload": {"amount": "f64"}}], "functions": [{"id": "enough", "for": "guard"}], "unfit": "ignore", "failed": "error"}, None]
    cols = {"t": {"kind": "tree", "values": tree}, "g": {"kind": "graph", "values": graph}, "m": {"kind": "machine", "values": machine}, "n": [1, 2, 3]}
    want = {"t": tree, "g": graph, "m": machine}

    def look(v, what):
        for k, w in want.items():
            _eq([None if x is None else json.loads(x) for x in v.read_column(k)], w, what + " " + k)
    v = VColio.create(path, cols)
    look(v, "dicts")
    v = VColio.create(path, dict(cols, t={"kind": "tree", "values": [None if x is None else json.dumps(x) for x in tree]}))
    look(v, "texts")
    v.append(cols)
    v.delete(0, 3)
    v.update(0, {"t": {"kind": "tree", "values": [tree[0]]}})
    v.compact()
    look(v, "changed")
    v.close()
    a = array.array
    flat = {"t": {"kind": "tree", "ends": a("Q", [3, 3, 5]), "parent": a("q", [-1, 0, 0, -1, 0]), "node_key": a("q", [1, 2, 3, 1, 2]), "nodes": {"v": {"kind": "f32", "values": [1, 2, 3, 4, 5]}, "s": list("abcde")}, "valid": [True, False, True]},
            "g": {"kind": "graph", "node_ends": [2, 2, 3], "edge_ends": [2, 2, 3], "source": [0, 1, 0], "target": [1, 1, 0], "form": "both", "directed": False, "edges": {"w": [1.0, 2.0, 3.0]}},
            "c": {"kind": "graph", "node_ends": [2, 2, 3], "edge_ends": [2, 2, 3], "start": [0, 1, 2, 0, 0, 1], "other": [1, 1, 0], "directed": [True, False, True]}}
    v = VColio.create(path, flat)
    got = [None if x is None else json.loads(x) for x in v.read_column("t")]
    _eq(got, [{"id": 1, "v": 1.0, "s": "a", "children": [{"id": 2, "v": 2.0, "s": "b"}, {"id": 3, "v": 3.0, "s": "c"}]}, None, {"id": 1, "v": 4.0, "s": "d", "children": [{"id": 2, "v": 5.0, "s": "e"}]}], "arrays: trees")
    got = [json.loads(x) for x in v.read_column("g")]
    _eq([[(e["source"], e["target"], e["w"]) for e in g["edges"]] for g in got], [[(0, 1, 1.0), (1, 1, 2.0)], [], [(0, 0, 3.0)]], "arrays: graphs")
    got = [json.loads(x) for x in v.read_column("c")]
    _eq([[(e["source"], e["target"], e["directed"]) for e in g["edges"]] for g in got], [[(0, 1, True), (1, 1, False)], [], [(0, 0, True)]], "arrays: starts")
    v.close()
    wide = [{"nodes": [{"id": "a"}, {"id": "b"}], "edges": [{"w": 1, "members": [{"node": "b", "side": "target", "n": 2}, {"node": "a", "n": None}, {"node": "b", "n": 1}]}, {"w": None, "members": []}], "directed": True, "hyper": True}, None]
    v = VColio.create(path, {"w": {"kind": "graph", "values": wide, "node_index": "all"}, "x": {"kind": "graph", "node_ends": [2, 3], "edge_ends": [2, 3], "member_ends": [3, 3, 4], "member": [1, 0, 1, 0], "side": [1, 2, 0, 0],
                             "members": {"n": [1, 2, 3, 4]}, "form": "in", "directed": True}})
    _eq([None if x is None else json.loads(x) for x in v.read_column("w")], wide, "edges with members")
    _eq([[[(m["node"], m.get("side"), m["n"]) for m in e["members"]] for e in json.loads(g)["edges"]] for g in v.read_column("x")], [[[(1, "source", 1), (0, "target", 2), (1, None, 3)], []], [[(0, None, 4)]]], "arrays: members")
    _eq(v.find_nodes("w", "b"), [(0, 1)], "ids with members")
    v.append({"w": {"kind": "graph", "values": wide}, "x": {"kind": "graph", "values": [wide[0], wide[1]]}})
    _raises(lambda: v.append({"w": {"kind": "graph", "values": [{"nodes": [{}], "edges": [{"source": 0, "target": 0}]}]}, "x": {"kind": "graph", "values": [None]}}), "both kinds of edges in one column")
    v.compact()
    _eq([None if x is None else json.loads(x) for x in v.read_column("w")], wide * 2, "edges with members, changed")
    v.close()
    for index in (True, "all", False, "auto"):
        v = VColio.create(path, {"t": {"kind": "tree", "values": tree, "index": index}, "g": {"kind": "graph", "values": graph, "node_index": index, "edge_index": index},
                                 "a": {"kind": "tree", "ends": [2, 2, 3], "parent": [-1, 0, -1], "node_key": {"kind": "u64", "values": [2**64 - 1, 7, 7]}, "index": index}})
        _eq([v.find_node("t", 0, "b.c"), v.find_node("t", 0, "x"), v.find_node("t", 1, "x"), v.find_node("t", 2, "x"), v.find_nodes("t", "x")], [2, None, None, 0, [(2, 0)]], "ids of trees")
        _eq([v.find_node("g", 0, 7), v.find_node("g", 0, 8), v.find_nodes("g", 5)], [1, None, [(0, 0)]], "ids of graphs")
        _eq([v.find_node("a", 0, 2**64 - 1), v.find_node("a", 0, -1 + 2**63), v.find_nodes("a", 7)], [0, None, [(0, 1), (2, 0)]], "ids of 64 bits")
        for wrong in (lambda: v.find_node("t", 0, 5), lambda: v.find_node("g", 0, "x"), lambda: v.find_node("g", 0, 5, edges=True), lambda: v.find_node("t", 9, "x"), lambda: v.find_node("a", 0, 2**64)):
            _raises(wrong, "a wrong question")
        v.close()
    for spec in ({"kind": "tree", "values": [{"children": 3, "$children": [4]}]}, {"kind": "tree", "values": ["{"]}, {"kind": "tree", "values": [{"a": [float("nan")]}]}, {"kind": "graph", "values": [{"nodes": [], "edges": [{}]}]},
                 {"kind": "machine", "values": [{"states": [], "transitions": []}]}, {"kind": "machine"}, {"kind": "tree"}, {"kind": "graph"}, {"kind": "graph", "node_ends": [1], "edge_ends": [1], "member_ends": [2], "member": [0]}, {"kind": "graph", "node_ends": [1], "edge_ends": [1], "member_ends": [1], "member": [1]}, {"kind": "tree", "ends": [5, 3], "parent": [-1, 0, 0]},
                 {"kind": "tree", "ends": [2**62], "parent": [-1]}, {"kind": "tree", "ends": [2], "parent": [-1]}, {"kind": "tree", "ends": [1], "parent": [7]}, {"kind": "tree", "ends": [1], "parent": [None]},
                 {"kind": "graph", "node_ends": [1], "edge_ends": [1], "source": [0], "target": [1]}, {"kind": "graph", "node_ends": [1], "edge_ends": [1], "start": [0], "other": [0]},
                 {"kind": "graph", "node_ends": [2], "edge_ends": [1], "start": [0, 9, 1], "other": [0]}, {"kind": "graph", "node_ends": [1], "edge_ends": [0], "source": [], "target": [], "form": "what"},
                 {"kind": "tree", "ends": [1], "parent": [-1], "nodes": {"a": [1, 2]}}, {"kind": "tree", "values": [{"a": 300}], "types": {"a": "u8"}},
                 {"kind": "tree", "values": tree, "index": "yes"}):
        _raises(lambda: VColio.create(path + "2", {"x": spec}), "refused: %r" % (spec,))



class _Point:
    """for _code: a class whose methods are looked at and never called"""
    def __init__(self, x, y=2, *rest, scale=1.5, **more):
        self.x, self.y = x, [y for _ in rest if more.get(_) or b"\x00\xff"]

    @property
    def size(self):
        try:
            return (self.x ** 2 + self.y ** 2) ** 0.5
        except (TypeError, ValueError) as e:
            raise RuntimeError(f"{e!r:>10}") from e

    @staticmethod
    def later(n):
        import os.path
        yield from (os.path.join(str(k), "a") for k in range(n) if k != 1 + 2j)

    @classmethod
    async def wait(cls, things):
        async with things as t:
            async for x in t:
                await x
        with things:
            del things


def _code(path):
    """methods in words: taken from live classes without calling them, stored, changed, read"""
    import json
    import dis
    here = sys.implementation.name == "cpython" and sys.version_info[:2] == (3, 14)
    values = [vcol.code_of(_Point, source=True), None, vcol.code_of(_code), vcol.code_of(_Point.size.fget.__code__), vcol.code_of(dis.dis)]
    v = VColio.create(path, {"c": {"kind": "code", "values": values}, "n": [1, 2, 3, 4, 5]})
    def check(row, value):
        _eq(row is None, value is None, "a null")
        if row is None:
            return
        got = json.loads(row)
        _eq((got["about"], [m["id"] for m in got["methods"]], [m.get("source") for m in got["methods"]]), (value["about"], [m["id"] for m in value["methods"]], [m.get("source") for m in value["methods"]]), "code")
        for g, w in zip(got["methods"], value["methods"]):
            _eq(g.get("constants", []), w["constants"], "constants of " + g["id"])
            _eq("words" in g, here, "words of " + g["id"])
            _eq("unknown" in g["about"], not here, "about " + g["id"])
    for row, value in zip(v.read_column("c"), values):
        check(row, value)
    first = json.loads(v.read_column("c")[0])
    _eq((first["about"]["class"], first["about"]["bases"], len(first["methods"]) >= 5), ("_Point", ["builtins.object"], True), "a class")
    init = first["methods"][0]["about"]
    _eq((init["arguments"], init["rest"], init["keywords"], init["keyword only"], init["defaults"], init["keyword defaults"]), (["self", "x", "y", "scale"], "rest", "more", 1, [2], {"scale": 1.5}), "arguments")
    if here:
        _eq(["import module", 0] in [[w[0], 0] for w in first["methods"][[m["id"] for m in first["methods"]].index("_Point.later")]["words"]], True, "an import is a word")
    # as it was read it can be written again, as texts and as dicts
    again = VColio.create(path + "2", {"c": {"kind": "code", "values": [x if x is None or k % 2 else json.loads(x) for k, x in enumerate(v.read_column("c"))]}})
    _eq(again.read_column("c"), v.read_column("c"), "written again")
    v.append({"c": {"kind": "code", "values": values[2:3]}, "n": [6]})
    v.delete(1, 1)
    check(v.read_column("c")[4], values[2])
    v.compact()
    check(v.read_column("c")[4], values[2])
    v.verify()
    for wrong in (3, "text", len, print):
        try:
            vcol.code_of(wrong)
        except TypeError:
            continue
        raise AssertionError("code_of(%r)" % (wrong,))
    for bad in ({"methods": [{"id": "f", "words": [["seal", 0], ["return", 0]]}]}, {"methods": [{"id": "f", "words": [["system", 0]]}]}, {"methods": 1}, {"kind": 1}):
        _raises(lambda: VColio.create(path + "3", {"c": {"kind": "code", "values": [bad]}}), "refused: %r" % (bad,))
    more = "match z:\n case {'a': [1, *_]}: pass\n case str(): pass\n" if sys.version_info >= (3, 10) else ""
    odd = compile(more + "x = %r\ny = '\\ud800'\nz = (b'\\x7fELF', 1e999, -0.0, 3j, ..., frozenset({1, 2}), %d)\n" % (("a", (None, True)), 1 << 5000), "odd", "exec")
    v = VColio.create(path + "4", {"c": {"kind": "code", "values": [vcol.code_of(odd)]}})
    _eq(json.loads(v.read_column("c")[0])["methods"][0]["constants"], vcol.code_of(odd)["methods"][0]["constants"], "constants of every kind")


def _arrow(path, pa, pq):
    """trees and graphs as Arrow types: in memory, in batches, through Parquet and Arrow files, and what is refused"""
    import json
    import pyarrow.ipc
    pick = {"kind": "labels", "values": [1, 2, 1], "levels": ["c", "b", "a"], "ordered": True}
    tree = {"kind": "tree", "ends": [2, 2, 3], "parent": [-1, 0, -1], "node_key": [1, 2, 1], "nodes": {"parent": [1.5, None, 2.5], "j": {"kind": "json", "values": ['{"a":[1,2]}', None, "[]"]}, "l": pick, "when": {"kind": "datetime", "unit": 7, "values": [0, None, 86400000]}, "day": {"kind": "datetime", "unit": 3, "values": [-1, None, 20000]}, "month": {"kind": "datetime", "unit": 1, "values": [-5, None, 600]}, "second": {"kind": "datetime", "unit": 6, "values": [-5, None, 600]},
            "m": {"kind": "matrix", "element": "f32", "shape": [2, 3], "values": struct.pack("18f", *range(18)), "valid": b"\1\0\1"}, "r": {"kind": "vector", "element": "u8", "ndim": 1, "shapes": memoryview(struct.pack("3I", 2, 0, 3)).cast("I"), "values": b"abcde"}}}
    graph = {"kind": "graph", "node_ends": [2, 2, 3], "edge_ends": [2, 2, 3], "source": [0, 1, 0], "target": [1, 1, 0], "form": "both", "directed": [True, False, True], "edges": {"w": [1.0, None, 3.0], "source": ["x", "y", None]}}
    cols = {"id": [1, 2, 3], "t": tree, "g": graph, "w": {"kind": "graph", "values": [{"nodes": [{"id": "a"}, {"id": "b"}], "edges": [{"members": [{"node": "b", "side": "target", "n": 2}, {"node": "a", "n": None}]}, {"members": []}], "directed": True, "hyper": True}, None, None]}}
    v = VColio.create(path, cols)
    names = list(cols)
    def same(a, b, what):
        _eq((len(a), [a.read_column(c) for c in names]), (len(b), [b.read_column(c) for c in names]), what)
    t = pa.table(v)
    _eq([t.schema.field(c).metadata[b"ARROW:extension:name"] for c in names[1:]], [b"vcol.tree", b"vcol.graph", b"vcol.graph"], "Arrow names")
    _eq([[(n["parent"], n["key"], n["parent_"], n["l"], n["r"]) for n in x] for x in t["t"].to_pylist()], [[(-1, 1, 1.5, "b", [97, 98]), (0, 2, None, "a", [])], [], [(-1, 1, 2.5, "b", [99, 100, 101])]], "a tree in Arrow")
    _eq(t["g"].to_pylist()[0]["edges"], [{"source": 0, "target": 1, "directed": True, "w": 1.0, "source_": "x"}, {"source": 1, "target": 1, "directed": False, "w": None, "source_": "y"}], "a graph in Arrow")
    _eq((t["w"].to_pylist()[0]["edges"], t["w"].to_pylist()[1]), ([{"members": [{"node": 1, "side": "target", "n": 2}, {"node": 0, "side": None, "n": None}]}, {"members": []}], None), "members in Arrow")
    def back(table, what, against=v):
        if os.path.exists(path + "2"):
            os.unlink(path + "2")
        with VColio(path + "2").writer() as w:
            w.write_arrow(table)
        same(VColio(path + "2"), against, what)
    back(v.arrow(), "Arrow at once")
    back(t, "pyarrow")
    back(pa.concat_tables([t.slice(0, 1), t.slice(1)]), "slices")
    back(pa.table(t.to_pandas(), schema=t.schema), "pandas")
    v.to_parquet(path + ".parquet")
    same(VColio.from_parquet(path + ".parquet", path + "2"), v, "Parquet")
    _eq(pq.read_schema(path + ".parquet").field("g").type, t.schema.field("g").type, "types in Parquet")
    v.to_arrow(path + ".arrow")
    same(VColio.from_arrow(path + ".arrow", path + "2"), v, "an Arrow file")
    v.to_parquet(path + ".parquet", columns=["g"], limit=1)
    _eq((pq.read_table(path + ".parquet").num_rows, pq.read_table(path + ".parquet").column_names), (1, ["g"]), "some columns and rows")
    # a table whose parts have other fields, another direction and other labels: one schema for all batches
    v.append(dict(cols, t={"kind": "tree", "ends": [1, 1, 1], "parent": [-1], "node_key": [9], "nodes": {"l": dict(pick, values=[1], levels=["a", "z"]), "late": [7]}},
                  g={"kind": "graph", "node_ends": [1, 1, 1], "edge_ends": [1, 1, 1], "source": [0], "target": [0], "directed": True, "edges": {"new": ["n"]}}))
    v.delete(1, 1)
    batches = pa.table(v.arrow_stream(batch_size=1)).to_batches()
    _eq(len(batches), 5, "a batch for each row")
    v.compact()                                                        # one image has every field in every row, null where a part did not know it; so does Arrow
    back(pa.Table.from_batches(batches), "a changed table in batches")
    back(v.arrow_stream(batch_size=2, filter=[("id", ">", 0)]), "a filter")
    v.compact()
    back(v.arrow(), "compacted")
    # what Arrow has no form for leaves as JSON
    v = VColio.create(path + "3", {"g": {"kind": "graph", "node_ends": [2], "edge_ends": [0], "source": [], "target": [], "nodes": {"m": {"kind": "matrix", "element": "u8", "ndim": 2, "shapes": memoryview(struct.pack("4I", 1, 2, 2, 2)).cast("I"), "values": b"abcdef"}}}})
    _eq([json.loads(x) for x in pa.table(v)["g"].to_pylist()], [json.loads(x) for x in v.read_column("g")], "matrices of many shapes")
    # other programs may write what is not right: an error, never a file that cannot be read
    good = pa.table(VColio.create(path + "3", {"t": {"kind": "tree", "ends": [2], "parent": [-1, 0]}, "g": {"kind": "graph", "node_ends": [2], "edge_ends": [1], "source": [0], "target": [1]}}))
    def told(name, type_, rows):
        f = pa.field("x", type_, metadata={"ARROW:extension:name": name})
        return pa.table([pa.array(rows, type_)], schema=pa.schema([f]))
    item = pa.struct([("parent", pa.int32())])
    node, edge = pa.struct([("name", pa.string())]), [("source", pa.int8()), ("target", pa.uint64())]
    g = lambda *fields: pa.struct([("nodes", pa.list_(node)), ("edges", pa.list_(pa.struct(edge + list(fields))))])
    m = pa.struct([("nodes", pa.list_(node)), ("edges", pa.list_(pa.struct([("members", pa.list_(pa.struct([("node", pa.int64()), ("side", pa.string())])))])))])
    two = [{"name": "a"}, {"name": None}]
    for t, ok in ((told("vcol.tree", pa.list_(item), [[{"parent": -1}, {"parent": 0}], None, []]), 3), (told("vcol.tree", pa.list_(item), [[{"parent": None}, {"parent": 0}]]), 1), (told("vcol.graph", g(), [{"nodes": two, "edges": [{"source": 1, "target": 0}]}]), 1),
                  (told("vcol.graph", m, [{"nodes": two, "edges": [{"members": [{"node": 1, "side": None}]}]}]), 1), (good, 1),
                  (told("vcol.tree", pa.list_(item), [[{"parent": 5}]]), 0), (told("vcol.tree", pa.list_(item), [[None]]), 0), (told("vcol.tree", pa.list_(pa.struct([("a", pa.int8())])), [[{"a": 1}]]), 0), (told("vcol.tree", pa.list_(pa.int64()), [[1]]), 0),
                  (told("vcol.tree", pa.int64(), [1]), 0), (told("vcol.tree", pa.list_(pa.struct([("parent", pa.string())])), [[{"parent": "a"}]]), 0), (told("vcol.graph", pa.list_(item), [[]]), 0), (told("vcol.graph", g(), [{"nodes": two, "edges": [{"source": 2, "target": 0}]}]), 0),
                  (told("vcol.graph", g(), [{"nodes": two, "edges": [{"source": None, "target": 0}]}]), 0), (told("vcol.graph", g(), [{"nodes": two, "edges": [{"source": 0, "target": 2**63}]}]), 0), (told("vcol.graph", g(("directed", pa.bool_())), [{"nodes": two, "edges": [{"source": 0, "target": 0, "directed": None}]}]), 0),
                  (told("vcol.graph", m, [{"nodes": two, "edges": [{"members": [{"node": 7, "side": None}]}]}]), 0), (told("vcol.graph", m, [{"nodes": two, "edges": [{"members": [{"node": 0, "side": "up"}]}]}]), 0),
                  (told("vcol.tree", pa.list_(pa.struct([("parent", pa.int64()), ("x", pa.list_(pa.string()))])), [[{"parent": -1, "x": ["a"]}]]), 0), (told("vcol.tree", pa.list_(pa.struct([("parent", pa.int64()), ("x", pa.list_(pa.int8()))])), [[{"parent": -1, "x": [None]}]]), 0)):
        if os.path.exists(path + "3"):
            os.unlink(path + "3")
        w = VColio(path + "3").writer()
        try:
            w.write_arrow(t)
            w.finish()
        except (ValueError, vcol.VcolError) as e:
            _eq(ok, 0, "refused: %s: %s" % (t.schema, e))
            w.abort()
        else:
            _eq(len(VColio(path + "3")), ok, "taken: %s" % t.schema)


def graph_files(path):
    """trees and graphs of other programs: files, arrays, NetworkX and SciPy (these two when they are installed)"""
    import json
    import warnings

    xml = b'<graphml><key id="w" for="edge" attr.name="w" attr.type="float"/><graph id="G" edgedefault="directed"><node id="a"/><node id="b"/><edge source="a" target="b"><data key="w">1.5</data></edge></graph></graphml>'
    want = {"nodes": [{"id": "a"}, {"id": "b"}], "edges": [{"source": "a", "target": "b", "w": 1.5}], "directed": True}
    v = VColio.from_graph(xml, path, "graphml")
    _eq([json.loads(x) for x in v.read_column("graph")], [want], "GraphML")
    v = VColio.from_graph(xml, path, "graphml", append=True)
    a = v.graph_arrays()
    _eq((list(a["node_ends"]), list(a["source"]), list(a["edges"]["w"]["values"]), a["edges"]["w"]["kind"], a["node_key"]), ([2, 4], [0, 0], [1.5, 1.5], "f32", ["a", "b", "a", "b"]), "arrays of graphs")
    _eq([json.loads(x) for x in VColio.create(path + "2", {"graph": a}).read_column("graph")], [want, want], "arrays written again")
    _eq(v.to_graph("edges", row=1), "source,target,w\na,b,1.5\n", "edges")
    v.to_graph("graphml", path + ".graphml", row=0)
    _eq([json.loads(x) for x in VColio.from_graph(path + ".graphml", path + "2").read_column("graph")], [want], "GraphML again")
    _raises(lambda: v.to_graph("newick"), "graphs as Newick")
    _raises(lambda: VColio.from_graph(b"<graphml>", path + "3", "graphml"), "half a file")
    _raises(lambda: VColio.from_graph(xml, path + "3"), "no format")
    _raises(lambda: VColio.from_graph(xml, path + "3", "graphml", names={"nose": "x"}), "names")
    t = VColio.from_graph(b"(a:1,b:2)c;(d,e);", path + "2", "newick")
    _eq(t.to_graph("newick"), "(a:1.0,b:2.0)c;\n(d,e);\n", "Newick")
    a = t.graph_arrays()
    _eq((list(a["parent"]), a["nodes"]["name"], a["nodes"]["length"]), ([-1, 0, 0, -1, 0, 0], ["c", "a", "b", None, "d", "e"], {"kind": "f64", "values": [None, 1.0, 2.0, None, None, None]}), "arrays of trees")
    kinds = [{"nodes": [{"id": 2**63 + 1, "kind": "p", "n": 5, "j": [1]}, {"id": 4, "kind": "q", "n": None, "j": None}], "edges": [{"source": 4, "target": 4, "kind": "e", "id": "x", "b": True}], "directed": False}, None]
    b = VColio.create(path + "3", {"graph": {"kind": "graph", "values": kinds}}).graph_arrays()
    c = VColio.create(path + "3", {"graph": b})
    _eq([x and json.loads(x) for x in c.read_column("graph")], kinds, "kinds and ids as arrays")
    c = c.graph_arrays()
    _eq((c["node_key"]["kind"], c["node_kind"]["levels"], c["nodes"]["n"], list(c["valid"])), ("u64", ["p", "q"], {"kind": "i64", "values": [5, None]}, [True, False]), "types of arrays")
    _eq(VColio.create(path + "3", {"tree": a}).to_graph("newick"), t.to_graph("newick"), "arrays of trees written again")
    with warnings.catch_warnings(record=True) as w:
        warnings.simplefilter("always")
        VColio.from_graph(b'{"nodes": [], "links": []}', path + "2", "node-link")
        _eq(len(w), 1, "a note")
    _raises(lambda: VColio.from_graph(b'{"nodes": [], "links": []}', path + "2", "node-link", strict=True), "strict")
    # arrays in one piece, as fields and as columns; nulls beside numbers
    import struct
    six = struct.pack("6f", 1, 2, 3, 4, 5, 6)
    x = {"kind": "vector", "element": "f32", "shape": [2], "values": six, "valid": b"\1\0\1"}
    g = {"kind": "graph", "node_ends": [3], "edge_ends": [2], "source": [0, 1], "target": [1, 2], "directed": True, "nodes": {"x": x, "n": {"kind": "i32", "values": memoryview(struct.pack("3i", 7, 0, 9)).cast("i"), "valid": b"\1\0\1"}},
         "edges": {"m": {"kind": "matrix", "element": "u8", "ndim": 2, "shapes": memoryview(struct.pack("4I", 1, 2, 2, 2)).cast("I"), "values": b"abcdef"}}}
    v = VColio.create(path + "2", {"graph": g})
    for masks in (False, True):
        a = v.graph_arrays(masks=masks)
        f = a["nodes"]["x"]
        _eq((f["kind"], f["element"], f["shape"], bytes(f["values"])[:8], bytes(f["values"])[16:], f["valid"].tolist()), ("vector", "f32", [2], six[:8], six[16:], [True, False, True]), "a field of vectors")
        f = a["nodes"]["n"]
        _eq((f["values"].tolist()[::2], f["valid"].tolist()) if masks else f["values"], ([7, 9], [True, False, True]) if masks else [7, None, 9], "nulls among numbers")
        f = a["edges"]["m"]
        _eq((f["ndim"], f["shapes"].tolist(), bytes(f["values"])), (2, [1, 2, 2, 2], b"abcdef"), "a field of matrices")
        _eq(VColio.create(path + "3", {"graph": a}).read_column("graph"), v.read_column("graph"), "arrays there and back")
    _eq(VColio.create(path + "2", {"x": x}).read_column("x"), [((2,), six[:8]), None, ((2,), six[16:])], "a column of vectors in one piece")
    for bad in {"shape": None}, {"shape": []}, {"shape": [0]}, {"shape": [-1]}, {"shape": [5]}, {"shape": [2] * 9}, {"shape": [2**31, 2**31]}, {"shape": ["a"]}, {"element": "f8"}, {"element": 4}, {"valid": b"\1"}, {"values": six[:-1]}, \
            {"shape": None, "shapes": b"abc"}, {"shape": None, "shapes": memoryview(struct.pack("2I", 2, 3)).cast("I"), "valid": None}, {"shape": None, "shapes": memoryview(struct.pack("2I", 2, 3)).cast("I"), "ndim": 0}:
        try:
            VColio.create(path + "2", {"x": dict(x, **bad)})
        except (ValueError, TypeError, OverflowError, vcol.VcolError):
            continue
        _fail("accepted: %r" % (bad,))
    try:
        import networkx as nx
    except ImportError:
        print("  no NetworkX here: its connector is not tested")
    else:
        for make in (nx.Graph, nx.DiGraph, nx.MultiGraph, nx.MultiDiGraph):
            g = make(name="g", n=[1, {"a": None}])
            g.add_node(1, kind="k", id="own", size=1.5)
            g.add_node("x", source=3)
            g.add_node(2)
            g.add_edge(1, 2, source="s", weight=2, kind="e")
            g.add_edge(2, "x", tags=["a"])
            if g.is_multigraph():
                g.add_edge(1, 2, key="second", weight=3)
            _raises(lambda: VColio.from_networkx(g, path + "2"), "ids of two types")
            g = nx.relabel_nodes(g, {"x": 7})
            h = VColio.from_networkx(g, path + "2").to_networkx()
            _eq((type(h), h.graph, dict(h.nodes(data=True))), (type(g), dict(g.graph), dict(g.nodes(data=True))), make.__name__)
            _eq(nx.utils.graphs_equal(g, h), True, make.__name__ + ": edges")
        d = nx.node_link_data(nx.karate_club_graph(), edges="edges")
        h = VColio.from_graph(json.dumps(d).encode(), path + "2", "node-link").to_networkx()
        _eq(nx.utils.graphs_equal(h, nx.karate_club_graph()), True, "node_link_data of NetworkX")
        text = VColio(path + "2").to_graph("node-link")
        _eq(nx.utils.graphs_equal(nx.node_link_graph(json.loads(text), edges="edges"), nx.karate_club_graph()), True, "node_link_graph of NetworkX")
        nx.write_graphml_xml(nx.les_miserables_graph(), path + ".graphml")
        h = VColio.from_graph(path + ".graphml", path + "2").to_networkx()
        _eq(nx.utils.graphs_equal(h, nx.les_miserables_graph()), True, "GraphML of NetworkX")
        VColio(path + "2").to_graph("graphml", path + ".graphml")
        h = nx.read_graphml(path + ".graphml")
        h.graph.clear()                                                # NetworkX writes its own defaults in there
        _eq(nx.utils.graphs_equal(h, nx.les_miserables_graph()), True, "GraphML for NetworkX")
        wide = {"nodes": [{"id": 1}, {"id": 2}, {"id": 3}], "edges": [{"w": 5, "members": [{"node": 1, "side": "source"}, {"node": 2}, {"node": 3, "side": "target"}]}], "directed": True, "hyper": True}
        v = VColio.create(path + "2", {"graph": {"kind": "graph", "values": [wide]}})
        _eq([json.loads(x) for x in VColio.from_networkx(v.to_networkx(), path + "3").read_column("graph")], [wide], "edges with members through NetworkX")
    try:
        import pyarrow as pa
        import pyarrow.parquet as pq
    except ImportError:
        print("  no pyarrow here: trees and graphs in Arrow are not tested")
    else:
        _arrow(path + "4", pa, pq)
    try:
        import torch
        from torch_geometric.data import Data, HeteroData
    except ImportError:
        print("  no PyTorch Geometric here: its connector is not tested")
    else:
        _pyg(path + "2", torch, Data, HeteroData)
    try:
        import numpy as np
        import scipy.io
        import scipy.sparse as sp
    except ImportError:
        print("  no SciPy here: its connector is not tested")
    else:
        for shape, dtype in ((5, 5), "float64"), ((3, 7), "float32"), ((4, 4), "int32"), ((2, 2), "bool"):
            m = sp.random_array(shape, density=0.4, format="coo", rng=np.random.default_rng(3))
            m.data = (m.data * 100).astype(dtype)
            b = VColio.from_scipy(m, path + "2").to_scipy()
            _eq((b.shape, b.dtype, (b.toarray() == m.toarray()).all()), (m.shape, m.dtype, True), "SciPy %s %s" % (shape, dtype))
        m = sp.coo_array(np.array([[1, 2, 0], [2, 0, 5], [0, 5, 0]]))
        v = VColio.from_scipy(m, path + "2", directed=False)
        _eq((json.loads(v.read_column("graph")[0])["directed"], (v.to_scipy().toarray() == m.toarray()).all()), (False, True), "a symmetric matrix")
        scipy.io.mmwrite(path + ".mtx", m, symmetry="symmetric")
        v = VColio.from_graph(path + ".mtx", path + "2")
        _eq((v.to_scipy().toarray() == m.toarray()).all(), True, "Matrix Market of SciPy")
        v.to_graph("mtx", path + ".mtx")
        _eq((scipy.io.mmread(path + ".mtx").toarray() == m.toarray()).all(), True, "Matrix Market for SciPy")


def main():
    if not getattr(vcol, "__version__", None):
        _fail("vcol.__version__ is missing")
    import vcol._vcol as _vcol  # noqa: F401  the extension must be present

    tmp = tempfile.mkdtemp(prefix="vcol-smoke-")
    path = os.path.join(tmp, "t.vcol")
    cols = {
        "id": [1, 2, 3, None, 5],
        "name": ["a", "b", None, "d", "e"],
        "score": [0.5, 1.5, 2.5, 3.5, 4.5],
    }
    vc = VColio.create(path, cols)
    with VColio(path) as t:
        _eq(t.rows, 5, "rows")
        _eq(t.columns(), ["id", "name", "score"], "columns")
        d = t.read_dict()
        _eq(d["id"], [1, 2, 3, None, 5], "read_dict id")
        _eq(d["name"], ["a", "b", None, "d", "e"], "read_dict name")
        got_cols = t.read_columns(["id", "name"])
        _eq(got_cols[0], [1, 2, 3, None, 5], "read_columns id")
        found = t.find("id", "2")
        _eq(found, [1], "find id=2")
        _eq(t.find("id", 2), [1], "find id=2, a number")
        _eq(t.find("score", 1.5, 3), [1, 2], "find score from 1.5 to 3, numbers")
        _eq(t.find("name", "b"), [1], "find a text")
        for wrong in (None, b"b"):
            try:
                t.find("name", wrong)
            except TypeError:
                pass
            else:
                _fail(f"find took {wrong!r}")
        if t.verify() is not True:
            _fail("verify did not return True")

    vc.append({"id": [6], "name": ["f"], "score": [5.5]})
    with VColio(path) as t:
        _eq(t.rows, 6, "rows after append")
        _eq(t.read_column("id"), [1, 2, 3, None, 5, 6], "id after append")

    vc.append_columns({"flag": [True, False, True, False, True, False]})
    with VColio(path) as t:
        _eq(t.columns(), ["id", "name", "score", "flag"], "columns after append_columns")
        _eq(t.read_column("flag"), [True, False, True, False, True, False], "flag")
        _eq(t.find("flag", True), [0, 2, 4], "find flag=True")
        t.verify()

    vc.fec_add(10)
    if vc.fec_verify() != 0:
        _fail("fec_verify reported corrupt shards on a healthy file")

    dt = VColio.epoch_to_dt(0, 8)
    if dt["year"] != 1970 or dt["month"] != 1 or dt["day"] != 1:
        _fail("epoch_to_dt(0) = %r" % (dt,))
    back = VColio.dt_to_epoch(dt, 8)
    _eq(back, 0, "dt_to_epoch round trip")

    url_path = os.path.join(tmp, "urls.vcol")
    VColio.create(
        url_path,
        {
            "url": {
                "kind": "url",
                "values": [
                    "https://www.example.com/a",
                    "https://api.example.com/b",
                    "https://bbc.co.uk/news",
                    None,
                ],
            }
        },
    )
    with VColio(url_path) as t:
        hits = t.url_find_domain("url", "example", "com")
        _eq(sorted(hits), [0, 1], "url_find_domain example.com")

    priv = os.path.join(tmp, "sign.sec")
    pub = os.path.join(tmp, "sign.pub")
    fp = VColio.keygen(priv, pub)
    if not fp or len(fp) < 16:
        _fail("keygen fingerprint %r" % (fp,))
    sig = vc.sign(priv)
    checked = vc.check_sig(pub, sig)
    if not checked:
        _fail("check_sig failed")
    if vc.read_verified(pub, sig) != open(vc.path, "rb").read():
        _fail("read_verified gave other bytes")

    csv_path = os.path.join(tmp, "in.csv")
    vcol_from_csv = os.path.join(tmp, "from_csv.vcol")
    jsonl_path = os.path.join(tmp, "out.jsonl")
    with open(csv_path, "w", encoding="utf-8") as f:
        f.write("id,name\n1,a\n2,b\n")
    VColio.convert(csv_path, vcol_from_csv)
    VColio.convert(vcol_from_csv, jsonl_path)
    with VColio(vcol_from_csv) as t:
        names = t.read_column("name")
        if names != ["a", "b"] and names != [b"a", b"b"]:
            # CSV inference may keep values as strings
            if [str(x) for x in names] != ["a", "b"]:
                _fail("csv round trip names %r" % (names,))
    if not os.path.isfile(jsonl_path) or os.path.getsize(jsonl_path) == 0:
        _fail("jsonl convert produced no output")

    try:
        import numpy as np
    except ImportError:
        np = None
    if np is not None:
        with VColio(path) as t:
            arr = t.to_numpy(col="score")
            if list(arr) != [0.5, 1.5, 2.5, 3.5, 4.5, 5.5]:
                _fail("to_numpy score %r" % (arr,))

    try:
        import pandas as pd
    except ImportError:
        pd = None
    if pd is not None:
        with VColio(path) as t:
            df = t.to_dataframe(cols=["id", "name"])
            names = [None if pd.isna(x) else x for x in df["name"]]
            _eq(names, ["a", "b", None, "d", "e", "f"], "to_dataframe name")

    info = vc.inspect()
    _eq(info["rows"], 6, "inspect rows")
    if "id" not in [c["name"] for c in info["columns"]]:
        _fail("inspect columns %r" % (info["columns"],))
    dump_path = os.path.join(tmp, "dump.csv")
    vc.dump(dump_path, columns=["id", "name"], where=["id=2:5"], format="csv")
    with open(dump_path, encoding="utf-8") as f:
        dumped = f.read().strip().splitlines()
    if dumped[0] != "id,name" or "2,b" not in dumped:
        _fail("dump where %r" % (dumped,))
    advice = vc.advise()
    if "segments" not in advice or "advice" not in advice:
        _fail("advise %r" % (advice,))

    more_csv = os.path.join(tmp, "more.csv")
    with open(more_csv, "w", encoding="utf-8") as f:
        f.write("name,score,id,flag\nf2,6.5,7,true\n")
    vc.append_file(more_csv)
    with VColio(path) as t:
        _eq(t.rows, 7, "rows after append_file")
        _eq(t.read_column("id")[-1], 7, "id after append_file")
    chain = vc.verify_file()
    if not chain.get("ok"):
        _fail("verify_file %r" % (chain,))
    if not chain.get("container"):
        _fail("append_file should produce a container")

    vcol.configure(untrusted=True)
    with VColio(path) as t:
        if t.verify() is not True:
            _fail("verify after configure(untrusted=True)")
    vcol.configure(untrusted=False, no_mmap=False, limit_mb=4096)

    docs_path = os.path.join(tmp, "docs.vcol")
    VColio.create(
        docs_path,
        {
            "id": ["u0", "u1", "u2"],
            "d": {
                "kind": "json",
                "mode": 2,
                "key": "id",
                "values": [
                    '{"id":"u0","val":0}',
                    '{"id":"u1","val":1}',
                    '{"id":"u2","val":2}',
                ],
            },
        },
    )
    with VColio(docs_path) as t:
        _eq(t.row_of("d", "u1"), 1, "row_of u1")
        _eq(t.row_of("d", "nope"), None, "row_of miss")

    int_docs = os.path.join(tmp, "int_docs.vcol")
    VColio.create(
        int_docs,
        {
            "id": [10, 20],
            "d": {
                "kind": "json",
                "mode": 2,
                "key": "id",
                "values": [
                    '{"id":10,"val":0}',
                    '{"id":20,"val":1}',
                ],
            },
        },
    )
    with VColio(int_docs) as t:
        _eq(t.row_of("d", "20", as_int=True), 1, "row_of as_int")

    loaded = vcol.read_vcol(path, lookup={"id": 2})
    _eq(loaded["id"], [2], "read_vcol lookup id=2")

    try:
        import duckdb
    except ImportError:
        duckdb = None
    if duckdb is not None:
        rel = VColio(path).to_duckdb()
        rows = rel.fetchall()
        if not rows:
            _fail("to_duckdb returned no rows")
        counted = VColio(path).query("SELECT count(*) FROM vcol").fetchall()[0][0]
        if counted < 1:
            _fail("query count %r" % (counted,))
        vcol.patch_duckdb()
        n = duckdb.sql("SELECT count(*) FROM '%s'" % path.replace("'", "''")).fetchall()[0][0]
        if n < 1:
            _fail("duckdb.sql vcol path count %r" % (n,))
        got = duckdb.read_vcol(path, lookup={"id": 2}).fetchall()
        if len(got) != 1:
            _fail("duckdb.read_vcol lookup %r" % (got,))

    # changes and versions
    vp = os.path.join(tmp, "versions.vcol")
    VColio.create(vp, {"id": [1, 2, 3, 4], "t": ["a", "b", "c", "d"]})
    v = VColio(vp)
    _eq(v.update_rows([2, 0], {"t": ["C", "A"]}, versioned=True, label="caps"), 1, "version of update_rows")
    _eq(v.delete_rows([1], versioned=True, scope=[{"columns": ["t"]}]), 2, "version of delete_rows")
    _eq(v.read_dict()["t"], ["A", "C", "d"], "table now")
    _eq(v.at(1).read_column("t"), ["a", "b", "c", "d"], "table at version 1")
    _eq(v.at(2).kept("id"), [True, False, True, True], "scope keeps only t")
    _eq([x["label"] for x in v.versions()], ["caps", None], "versions")
    _eq(v.diff(2)["rows_removed"], [1], "diff")
    _eq(v.drop_columns(["id"]), None, "permanent change makes no version")
    _eq(v.restore(1, versioned=True) is not None, True, "restore")
    _eq(v.read_dict()["t"], ["a", "b", "c", "d"], "after restore")
    v.scope_save("s", [{"rows": [0], "where": [("t", "eq", "a")]}])
    _eq(list(v.scopes()), ["s"], "scopes")
    v.versions_pack()
    _eq(v.at(1).read_column("t"), ["a", "b", "c", "d"], "version 1 after packing")
    dp = os.path.join(tmp, "docs_arrow.vcol")
    VColio.create(dp, {"d": {"kind": "json", "values": ['{"a": 1, "l": [{"s": "x"}]}', '{"a": 2, "l": []}']}})
    caps = VColio(dp).arrow(paths=True).__arrow_c_array__()
    _eq(["arrow_schema" in repr(caps[0]), "arrow_array" in repr(caps[1])], [True, True], "arrow paths")
    v.versions_drop(2**63)
    # JPEG files: stored as they are, back byte for byte
    import base64
    jpg = base64.b64decode(
        "/9j/4AAQSkZJRgABAQAAAQABAAD//gAtSGFuZG1hZGUgU29mdHdhcmUsIEluYy4gSW1hZ2UgQWxjaGVteSB2MS45Cv/bAEMADQkKCwoIDQsKCw4ODQ8TIBUTEhITJxweFyAuKTEwLikt"
        "LDM6Sj4zNkY3LC1AV0FGTE5SU1IyPlphWlBgSlFST//bAEMBDg4OExETJhUVJk81LTVPT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT//AABEI"
        "AB4AMgMBEQACEQEDEQH/xAAbAAADAAIDAAAAAAAAAAAAAAAEBQYAAgEDB//EAC8QAAIBAwMCAwUJAAAAAAAAAAECAwAEEQUhMRITQUJhFCJRgZIGIzJSU3Gx0eH/xAAZAQADAQEBAAAA"
        "AAAAAAAAAAACAwQBBQD/xAAhEQACAgICAgMBAAAAAAAAAAAAAQIRAyESMQQTIkJRcf/dAAQABf/aAAwDAQACEQMRAD8AWPp8jjaNvmK5UbOtLJD9Fk+j3c1wFhiZifDwFV486gqkJbi3"
        "aDR9noIUHtkxaTnoi/CB+9BLy5fVA8LEmoRraXDxcId1J5xVWLJzjYia4sDbsFMBsnx2pouz/9CEtrfALxOpyMFTyK0PlqjC0YOCNxzRUYeiSSDGxJ+VcQqNLkmLESHkZfHOfhQWNgkD"
        "JCZj05AHJJPFHCDk6Rs5JKz/0ZrXrcuhk7fUY84IOxFS+O/XKpdMqyfKNoB022DxlwB1Mds0WWTcqRJIKe3BOCuT6UtOgQc2cmT9zJ9JpnsZ7ZSGeXq7fXLG/gr/AO0qWKL7Q9ZJLZ//"
        "0ljavN33WdVDg79OwIrmSx8douxSUkFw3IYdeerPlPjQpuLsOSvRxds0sXTGAmRuoHJPNN97FesE03RUsVb2h+45OQnlT09TRznb6J+CuxkT0L7jIg/Ku38ULTq7CVH/0+rvN+oa5w8B"
        "ndbWEzyl5WAzk81RbeidsmJr+aS6MwACnyn4VQ/H1TGQyOPRS6Vd2c0Kr25lkxucgjNR5PFlDbKFm5BVxc21qodu6SN9gP7qZY23SDcj/9RXb6xFeh3ELphsHcVDOLh2O/hvLdpGuVjJ"
        "PqaUptm0LzrEoJ91fpFM4S/TNH//2Q=="
    )
    jp = os.path.join(tmp, "jpeg.vcol")
    VColio.create(jp, {"img": {"kind": "files", "media": "image", "values": [jpg, None, jpg[:300]]}}, optimize=1)
    _eq(VColio(jp).read_column("img"), [jpg, None, jpg[:300]], "jpeg files")
    _eq(b"vcol.jpeg" in open(jp, "rb").read(), False, "jpeg files are not packed")
    VColio.create(jp, {"img": {"kind": "files", "media": "image", "values": [jpg, None, jpg[:300]]}}, lepton=True)
    _eq(VColio(jp).read_column("img"), [jpg, None, jpg[:300]], "jpeg files as Lepton files")
    _eq(v.versions(), [], "versions dropped")

    # arrays, files, clips
    import struct
    kinds = os.path.join(tmp, "kinds.vcol")
    f3 = lambda *a: struct.pack("<3f", *a)
    VColio.create(kinds, {
        "vec": {"kind": "vector", "values": [[1.0, 2.0, 3.0], None, [4.0, 5.0, 6.0]]},
        "img": {"kind": "image", "element": "u8", "values": [((2, 2, 3), bytes(range(12))), ((1, 1, 3), b"abc"), None]},
        "file": {"kind": "files", "media": "image", "values": [b"\x89PNG\r\n\x1a\nxx", b"raw", None]},
        "clip": {"kind": "clips", "fps": 25, "sample_rate": 8000,
                 "video": {"element": "u8", "values": [((1, 2, 2, 3), bytes(12))] * 3},
                 "audio": {"element": "i16", "values": [((4, 1), bytes(8))] * 3}},
    })
    got = VColio(kinds).read_dict()
    _eq(got["vec"], [((3,), f3(1, 2, 3)), None, ((3,), f3(4, 5, 6))], "vector")
    _eq(got["img"], [((2, 2, 3), bytes(range(12))), ((1, 1, 3), b"abc"), None], "image")
    _eq(got["file"], [b"\x89PNG\r\n\x1a\nxx", b"raw", None], "files")
    _eq(got["clip"][0], (((1, 2, 2, 3), bytes(12)), ((4, 1), bytes(8))), "clips")

    # streams: batches in and out, one value in pieces, Arrow streams
    sp = os.path.join(tmp, "stream.vcol")
    big = bytes(range(256)) * 9000
    img = lambda *x: {"kind": "files", "media": "image", "values": list(x)}
    st = VColio(sp)
    with st.writer(batch_rows=1000) as w:
        for k in range(0, 2500, 100):
            w.write({"id": list(range(k, k + 100)), "name": ["n%d" % (i % 7) if i % 5 else None for i in range(k, k + 100)], "f": img(*[b"x%d" % i for i in range(k, k + 100)])})
        w.write_from({"id": [2500], "name": ["last"], "f": img(b"")}, {"f": io.BytesIO(big)}, chunk=70001)
        _eq(os.path.exists(sp), False, "a new table is not there before the end")
        _eq(w.rows_written(), 2501, "rows written")
    _eq(st.stats()["nsegments"], 3, "gathered into segments")
    sizes, ids = [], []
    with st.scan(["id", "f"], batch_size=600, batch_bytes=100000) as sc:
        for b in sc:
            _eq(sc.rows(), b["id"], "row numbers")
            sizes.append(len(b["id"]))
            ids += b["id"]
    _eq((ids, max(sizes) <= 600, sizes[-1]), (list(range(2501)), True, 1), "scan")
    _eq([b["id"] for b in st.scan(["id"], filter=[("id", ">=", 2490), ("name", "is_not_null")], batch_size=5)], [[2491, 2492, 2493, 2494, 2496], [2497, 2498, 2499, 2500]], "filtered scan")
    with st.open_value("f", 2500) as f:
        _eq(f.seek(-3, 2), len(big) - 3, "seek")
        _eq((f.read(), f.seek(300000), f.read(10)), (big[-3:], 300000, big[300000:300010]), "pieces")
    try:
        with VColio(sp).writer() as w:
            w.write({"id": [1]})
            raise KeyError("stop")
    except KeyError:
        pass
    _eq(len(st), 2501, "an exception leaves the old table")
    with st.writer("upsert", key="id") as w:
        w.write({"id": [7, 9000], "name": ["seven", "new"], "f": img(b"a", b"b")})
        w.write({"id": [7], "name": ["again"], "f": img(b"c")})
    with st.writer("update") as w:
        w.write({"name": ["zero"]}, rows=[0])
    with st.writer("delete") as w:
        w.write(None, rows=[1, 2, 1])
    _eq((len(st), st.read_column("name", 0, 2), st.read_column("name")[-2:]), (2500, ["zero", "n3"], ["new", "again"]), "upsert, update, delete")
    cp = os.path.join(tmp, "copy.vcol")
    _eq(st.copy(cp, filter=[("id", "<", 100)]), 98, "copy")
    _eq(VColio(cp).read_column("name"), st.read_column("name", 0, 97) + ["again"], "copied")
    ap = os.path.join(tmp, "arrow.vcol")
    with VColio(ap).writer() as w:
        w.write_arrow(st.arrow_stream(["id", "name"], batch_size=700))
        w.write_arrow(st.arrow(["id", "name"], 0, 10))
    _eq(VColio(ap).read_column("id"), st.read_column("id") + st.read_column("id", 0, 10), "arrow stream")
    # many operations in one call
    mp = os.path.join(tmp, "many.vcol")
    VColio.create(mp, {"id": array.array("i", range(1000)), "x": memoryview(array.array("d", [i / 2 for i in range(1000)])), "s": ["s%d" % (i % 10) for i in range(1000)]})
    mt = VColio(mp)
    _eq((mt.read_column("id"), mt.read_column("x")), (list(range(1000)), [i / 2 for i in range(1000)]), "columns from memory")
    made = mt.apply([("update", [5, 6, 5], {"x": [1.0, 2.0, 3.0]}), ("append", {"id": [2000, 7], "x": [0.0, 0.0], "s": ["a", "b"]}), ("delete", array.array("q", [0, 6])),
                     ("upsert", "id", {"id": [7, 3000], "x": [7.5, 8.5], "s": ["c", None]}), ("update", [9], {"s": ["nine"]})], versioned=True)
    _eq((made, len(mt), len(mt.versions())), (1, 1000, 1), "one version for five operations")
    _eq(mt.read_ranges([(0, 5), (6, 2), (997, 3), (3, 1)]), [[1, 2, 3, 4, 5, 9, 10, 2000, 7, 3000, 4], [0.5, 1, 1.5, 2, 3.0, 4.5, 5, 0, 7.5, 8.5, 2], ["s1", "s2", "s3", "s4", "s5", "nine", "s0", "a", "c", None, "s4"]], "ranges after many changes")
    _eq(mt.find_many("id", [7, 12345, 1, None, 7]), [[998], [], [0], [], [998]], "many keys")
    _eq([len(x) for x in mt.find_many("s", ["s1", "nine", ""])], [100, 1, 0], "many texts")
    _eq(mt.at(1).read_column("id"), list(range(1000)), "the version before")
    for bad in [("remove", [1]), ("delete",), ("delete", [99999]), ("update", [1], {"nope": [1]}), ("append", {"id": [1]})]:
        try:
            mt.apply([("delete", [1]), bad])
        except (ValueError, _vcol.VcolError):
            pass
        else:
            raise AssertionError("accepted %r" % (bad,))
    _eq(len(mt), 1000, "a refused call changes nothing")
    # files from anyone
    sp = os.path.join(tmp, "safe.vcol")
    cols = {"id": array.array("i", range(100)), "s": ["s%d" % i if i % 3 else None for i in range(100)], "x": array.array("d", [i / 4 for i in range(100)])}
    VColio.create(sp, cols, safe=True)
    want = [{"name": "x", "type": "f8"}, {"name": "id", "type": "i8"}, {"name": "s", "type": "text"}]
    with vcol.open_safe(sp, schema=want) as sf:
        _eq((sf.columns(), sf.read_column("id"), sf.read_column("s"), sf.signed_by), (["id", "s", "x"], list(range(100)), cols["s"], None), "safe file")
    with open(sp, "rb") as f:
        good = bytearray(f.read())
    for at in (40, 100, len(good) // 2, len(good) - 100):
        bad = bytearray(good); bad[at] ^= 1
        with open(sp, "wb") as f:
            f.write(bad)
        _raises(lambda: vcol.open_safe(sp), "a changed byte in a safe file")
    with open(sp, "wb") as f:
        f.write(good)
    hp = os.path.join(tmp, "hashes.vcol")
    VColio.create(hp, cols, safe=True, hashes=True)
    with open(hp, "rb") as f:
        _eq(b"vcol.hashes" in f.read(), True, "the record vcol.hashes")
    with vcol.open_safe(hp, schema=want) as sf:
        _eq(sf.read_column("s"), cols["s"], "safe file with hashes")
    with vcol.open_safe(hp, schema=want, parts=True) as sf:
        _eq((sf.columns(), sf.read_column("s"), sf.read_column("x")), (["id", "s", "x"], cols["s"], list(cols["x"])), "safe file in parts")
    _raises(lambda: VColio.create(sp, cols, hashes=True), "hashes in a normal file")
    k1, p1, k2, p2 = (os.path.join(tmp, n) for n in ("k1", "p1", "k2", "p2"))
    fp = VColio.keygen(k1, p1)
    VColio.keygen(k2, p2)
    _eq(vcol.sign_inside(hp, k1, file="hashes.vcol", version=3), fp, "sign_inside")
    for parts in (False, True):
        with vcol.open_safe(hp, keys=[p2, p1], file="hashes.vcol", min_version=3, parts=parts) as sf:
            _eq((sf.signed_by, sf.signed["file"], sf.signed["version"], len(sf.signed["time"]), sf.read_column("id")), (fp, "hashes.vcol", "3", 20, list(range(100))), "signed inside")
        _raises(lambda: vcol.open_safe(hp, keys=[p2], parts=parts), "a key that did not sign")
        _raises(lambda: vcol.open_safe(hp, keys=[p1], min_version=4, parts=parts), "an old version")
    xp, secret = hp + "x", os.urandom(32)
    vcol.seal(hp, xp, secret)
    for parts in (False, True):
        with vcol.open_safe(xp, keys=[p1], secret=secret, parts=parts) as sf:
            _eq(sf.read_column("s"), cols["s"], "encrypted")
        _raises(lambda: vcol.open_safe(xp, secret=os.urandom(32), parts=parts), "another secret")
    _raises(lambda: vcol.seal(hp, xp, b"short"), "a short secret")
    vcol.seal(mp, xp, secret)
    _raises(lambda: vcol.open_sealed(xp, secret), "an encrypted table with changes")
    np = os.path.join(tmp, "normal.vcol")
    VColio.create(np, cols)
    vcol.seal(np, xp + "2", secret)
    with vcol.open_sealed(xp + "2", secret) as sf:
        _eq(sf.read_column("s"), cols["s"], "an encrypted normal file")
    back = os.path.join(tmp, "back.vcol")
    vcol.unseal(xp, back, secret)
    with open(back, "rb") as f, open(mp, "rb") as g:
        _eq(f.read() == g.read(), True, "decrypted")
    vcol.sign_remove(hp)
    _raises(lambda: vcol.open_safe(hp, keys=[p1]), "signatures taken off")
    _raises(lambda: vcol.open_safe(sp, schema=want[:2]), "another schema")
    _raises(lambda: vcol.open_safe(sp, limits={"max_rows": 99}), "too many rows")
    _raises(lambda: vcol.open_safe(mp), "a normal file in place of a safe one")
    _raises(lambda: VColio.create(sp, {"d": {"kind": "json", "values": ['{"a": 1}']}}, safe=True), "documents in a safe file")
    nested(vcol, VColio, os.path.join(tmp, "nested.vcol"))
    graph_files(os.path.join(tmp, "nested_files.vcol"))
    _code(os.path.join(tmp, "code.vcol"))
    plain = os.path.join(tmp, "names.vcol")
    VColio.create(plain, {"a": [1, 2]})
    kept_names(plain)
    _eq(leftovers(tmp), [], "no temporary files stay")

    print("smoke ok", vcol.__version__, sys.version.split()[0])
    return 0


if __name__ == "__main__":
    sys.exit(main())
