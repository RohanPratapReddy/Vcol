"""Objects that other programs have dumped (SPEC 19.22, utils/graphs/pickle.c): what Python wrote is compared with the graph that Vcol makes of it, value by value and
with who refers to whom; then dumps that are cut, changed or made to do harm.   objects.py [HOW_MANY [SEED]]      needs the Python package on PYTHONPATH and $TMPDIR"""
import base64
import collections
import copyreg
import datetime
import decimal
import enum
import fractions
import json
import marshal
import math
import os
import pickle
import random
import resource
import struct
import sys
import time
import zlib

from vcol import VColio

from objects_samples import SAMPLES

T = os.path.join(os.environ["TMPDIR"], "objects_%d" % os.getpid())
good = 0
SEEDS = os.environ.get("OBJECT_SEEDS")
FUZZ = {"pickle": b"a", "marshal": b"b", "java": b"c", "v8": b"d", "gob": b"e"}
FAILED = []


def check(ok, what):
    global good
    if ok:
        good += 1
    else:
        FAILED.append(str(what)[:600])
        if len(FAILED) <= 12:
            print("FAILED:", FAILED[-1])


class Plain:
    pass


class Slots:
    __slots__ = ("a", "b")


class Both(Slots):
    pass


class Made:
    def __init__(self, *a):
        self.a = a

    def __reduce__(self):
        return Made, self.a, {"extra": 1, "more": [2]}


class State:
    def __getstate__(self):
        return (1, "two", [3])

    def __setstate__(self, s):
        pass


class Named:
    def __new__(cls, *a, **k):
        return object.__new__(cls)

    def __getnewargs_ex__(self):
        return (7,), {"key": "v"}


class MyList(list):
    pass


class MyDict(dict):
    pass


class Colour(enum.Enum):
    RED = 1


def function(x):
    return x


# ---------------------------------------------------------------- one graph, and its comparison with an object

WORDS = {"bytes", "text", "int", "float", "number", "complex", "tuple", "set", "frozenset", "dict", "map", "name", "date", "time", "datetime", "timedelta", "decimal", "fraction", "left out"}


class Graph:
    def __init__(self, text, data):
        g = json.loads(text)
        self.nodes, self.data = g["nodes"], data
        self.at = {}
        for e in g["edges"]:
            key = (e["source"], e["kind"], e.get("at"))
            assert key not in self.at, "two edges at one place"
            self.at[key] = e["target"]
        self.used = set()
        self.node_of, self.object_of, self.inside = {}, {}, set()

    def cells(self, n, role, cell):
        """the values of a cell in their order: (name, ref)   ref: ("node", number) or ("in", JSON)"""
        c, out = self.nodes[n].get(cell), []
        if c is None:
            return out
        items = c.items() if isinstance(c, dict) else c if cell in ("entries", "fields") else [(None, x) for x in c]
        for k, (name, x) in enumerate(items):
            key = self.at.get((n, "key", k))
            t = self.at.get((n, role, k))
            assert t is None or x is None, "an edge and a value"
            name = ("node", key) if key is not None else ("in", name)
            self.used |= {(n, "key", k), (n, role, k)}
            out.append((name, ("node", t) if t is not None else ("in", x)))
        return out


def number(j):
    if isinstance(j, dict) and list(j) == ["int"]:
        return int(j["int"], 16)
    if isinstance(j, dict) and list(j) == ["float"]:
        return float(j["float"])
    return j


def same_float(a, b):
    return isinstance(b, float) and (a == b and math.copysign(1, a) == math.copysign(1, b) or a != a and b != b)


def cls_name(o):
    t = o if isinstance(o, type) else type(o)
    return t.__module__ + "." + t.__qualname__


class Compare:
    def __init__(self, g, protocol, marshalled=False):
        self.g, self.p, self.m, self.todo, self.keep = g, protocol, marshalled, [], []

    def old(self, name):
        """names as Python 2 had them: protocols 0 to 2"""
        if self.p is not None and self.p < 3 and name == "builtins.int":
            return "__builtin__.long"
        return {"builtins": "__builtin__", "copyreg": "copy_reg"}.get(name.split(".")[0], name.split(".")[0]) + name[name.index("."):] if self.p is not None and self.p < 3 else name

    def whole(self, o):
        self.same(o, ("node", 0), "root")
        while self.todo:
            self.node(*self.todo.pop())
        every = set(self.g.at)
        assert every <= self.g.used, "edges that nobody expects: %s" % sorted(every - self.g.used, key=str)[:3]
        assert set(range(len(self.g.nodes))) == set(self.g.object_of), "nodes that nobody expects"

    def same(self, o, ref, where):
        if ref[0] == "node":
            n = ref[1]
            if id(o) in self.g.node_of:
                assert self.g.node_of[id(o)] == n, "%s: one object is two nodes" % where
            elif n in self.g.object_of:                                # equal plain values may be one object for pickle
                other = self.g.object_of[n]
                assert type(other) is type(o) and isinstance(o, (str, bytes, int, float, tuple, frozenset, type(None))) and repr(other) == repr(o), "%s: two objects are one node" % where
            else:
                self.g.node_of[id(o)] = n
                self.g.object_of[n] = o
                self.keep.append(o)
                self.todo.append((o, n, where))
            return
        j = ref[1]
        if isinstance(o, (list, dict, set)) and type(o) in (list, dict, set):
            assert id(o) not in self.g.inside, "%s: a shared object stands inside of two" % where
            assert id(o) not in self.g.node_of, "%s: a shared object is a node and a value" % where
            self.g.inside.add(id(o))
            self.keep.append(o)
        self.value(o, j, where)

    def value(self, o, j, where):
        def need(ok):
            assert ok, "%s: %r is %s" % (where, o, json.dumps(j)[:200])
        t = type(o)
        if o is None or t is bool:
            need(j is o)
        elif t is int:
            need(type(number(j)) is int and number(j) == o)
        elif t is float:
            need(same_float(o, number(j)))
        elif t is str:
            try:
                o.encode()
                need(j == o)
            except UnicodeEncodeError:
                need(j == {"text": o.encode("utf-8", "surrogatepass").hex()})
        elif t in (bytes, bytearray):
            need(j == {"bytes": bytes(o).hex()})
        elif t is list:
            need(isinstance(j, list) and len(j) == len(o))
            for k, x in enumerate(o):
                self.same(x, ("in", j[k]), where + "[%d]" % k)
        elif t is tuple:
            need(list(j) == ["tuple"] and len(j["tuple"]) == len(o))
            for k, x in enumerate(o):
                self.same(x, ("in", j["tuple"][k]), where + "(%d)" % k)
        elif t in (set, frozenset):
            need(list(j) == [t.__name__] and len(j[t.__name__]) == len(o))
            got, own = j[t.__name__], list(o)
            if self.p is None and all(type(x) is int for x in own):    # marshal sorts them
                got, own = sorted(got), sorted(own)
            for x, y in zip(own, got):
                self.same(x, ("in", y), where + "{}")
        elif t is dict:
            if isinstance(j, dict) and list(j) == ["dict"] and isinstance(j["dict"], list):
                pairs = j["dict"]
            else:
                need(isinstance(j, dict) and not (len(j) == 1 and next(iter(j)) in WORDS))
                pairs = list(j.items())
            need(len(pairs) == len(o))
            for (k, x), (a, b) in zip(o.items(), pairs):
                self.same(k, ("in", a), where + ".key")
                self.same(x, ("in", b), where + "." + str(k)[:20])
        elif t is complex:
            need(j == {"complex": [o.real, o.imag]})
        elif t is datetime.datetime:
            need(j == {"datetime": o.isoformat()})
        elif t is datetime.date:
            need(j == {"date": o.isoformat()})
        elif t is datetime.time:
            need(j == {"time": o.isoformat()})
        elif t is datetime.timedelta:
            need(j == {"timedelta": [o.days, o.seconds, o.microseconds]})
        elif t is decimal.Decimal:
            need(j == {"decimal": str(o)})
        elif t is fractions.Fraction:
            need(list(j) == ["fraction"] and fractions.Fraction(j["fraction"]) == o)
        elif isinstance(o, type) or t is type(function):
            need(j == {"name": self.old(o.__module__ + "." + o.__qualname__)})
        elif numpy and isinstance(o, numpy.generic):
            need(list(j) == ["number"] and j["number"][0] == o.dtype.str)
            x, y = j["number"][1], o.item()
            need(same_float(float(y), float(x)) if isinstance(y, float) else x == y)
        else:
            need(False)

    def node(self, o, n, where):
        g, v, t = self.g, self.g.nodes[n], type(o)
        kind = v["kind"]

        def need(ok, what=""):
            assert ok, "%s: %s %s is %s" % (where, t.__name__, what, json.dumps(v)[:300])

        def every(role, cell, want, names=False):
            got = g.cells(n, role, cell)
            need(len(got) == len(want), cell)
            for (a, b), (k, x) in zip(got, want):
                if names:
                    self.same(k, a, where + "." + cell + ".key")
                self.same(x, b, where + "." + cell)
        items, entries, fields, args, cls, state = [], [], [], [], None, None
        if kind == "value":
            return self.value(o, v["value"], where)
        if kind == "bytes" and v.get("value") is not None:             # a short one, as the whole
            return self.value(o, v["value"], where)
        if kind == "bytes":
            need(isinstance(o, (bytes, bytearray)) and g.data(n) == bytes(o))
            return None
        if kind == "array":
            need(numpy is not None and t is numpy.ndarray and v["array"] == o.dtype.str and v["shape"] == list(o.shape))
            need(g.data(n) == o.tobytes("F" if v["order"] == "F" else "C"), "numbers")
            return None
        if t is list:
            want, items = "list", o
        elif t is tuple:
            want, items = "tuple", o
        elif t in (set, frozenset):
            want, items = t.__name__, list(o)
        elif t is dict:
            want, entries = "dict", list(o.items())
        elif t is collections.OrderedDict:
            want, cls, entries = "call", "collections.OrderedDict", list(o.items())
        elif t is collections.defaultdict:
            want, cls, args, entries = "call", "collections.defaultdict", [o.default_factory], list(o.items())
        elif t is collections.deque:
            want, cls, items = "call", "collections.deque", list(o)
            args = v.get("args") and [()] or []                        # deque writes an empty tuple, and its length when it has one
        elif t in (Plain, Slots, Both, State, MyList, MyDict):
            want, cls = "object", cls_name(o)
            if t is MyList:
                items = list(o)
            if t is MyDict:
                entries = list(o.items())
            if t is State:
                state = (1, "two", [3])
            else:
                fields = list(getattr(o, "__dict__", {}).items()) + [(k, getattr(o, k)) for k in ("a", "b") if t in (Slots, Both) and hasattr(o, k)]
            if self.p < 2 and t in (MyList, MyDict):                   # made from a list with the items
                items, entries, args = [], [], [list(o) if t is MyList else dict(o)]
        elif t is Made:
            want, cls, args, fields = "call", cls_name(o), list(o.a), [("extra", 1), ("more", [2])]
        elif t is Colour:
            want, cls, args = "call", cls_name(o), [o.value]
        elif t is Named:
            want, cls = "object", cls_name(o)
            need(v["args"] == [[None, 7], ["key", "v"]], "arguments")
            args = None
        else:
            return need(False, "unknown")
        need(kind == want, want)
        if cls:
            need(v["class"] == self.old(cls), "class")
        if self.p is None and t in (set, frozenset) and all(type(x) is int for x in o):
            need(sorted(v.get("items") or []) == sorted(o), "items")       # marshal sorts them
        else:
            every("item", "items", [(None, x) for x in items])
        every("entry", "entries", entries, True)
        if t in (Slots, Both) and g.nodes[n].get("fields"):
            fields.sort(key=lambda f: list(k for k, _ in self.names(n)).index(f[0]))
        every("field", "fields", fields, True)
        if args is not None:
            every("arg", "args", [(None, x) for x in args])
        else:
            g.used |= {k for k in g.at if k[0] == n and k[1] == "arg"}
        if state is not None:
            need(json.dumps(v["state"]) == json.dumps({"tuple": [1, "two", [3]]}), "state")

    def names(self, n):
        return [(k[1], x) for k, x in self.g.cells(n, "field", "fields")]


try:
    import numpy
except ImportError:
    numpy = None


def bring(data, format, path=None):
    """-> (texts of the graphs, about, data(row, node))"""
    if SEEDS and format in FUZZ and len(data) < 4000:                  # first inputs for the fuzz target FUZZ_FILES
        with open(os.path.join(SEEDS, "%s_%08x" % (format, zlib.crc32(data))), "wb") as f:
            f.write(FUZZ[format] + data)
    v = VColio.from_graph(data, path or T + ".vcol", format)
    texts, about = v.read_column("graph"), v.read_column("about")
    arrays = []

    def of(row, node):
        if not arrays:
            a = v.graph_arrays()
            arrays.extend((a, a["nodes"]["data"]["values"]))
        first = 0 if row == 0 else int(arrays[0]["node_ends"][row - 1])
        b = arrays[1][first + node]
        assert json.loads(texts[row])["nodes"][node]["data"] == base64.b64encode(b).decode(), "the bytes in the text"
        return b
    return texts, [json.loads(x) if isinstance(x, str) else x for x in about], of


def compare(o, data, format, protocol=None):
    import warnings
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        texts, about, of = bring(data, format)
    assert len(texts) == 1 and about[0]["format"] == format
    if protocol is not None:
        assert about[0]["protocol"] == (protocol if protocol >= 2 else 0), about
    Compare(Graph(texts[0], lambda n: of(0, n)), protocol).whole(o)
    return about[0]


# ---------------------------------------------------------------- random objects

class Make:
    def __init__(self, r, only_plain, protocol=5):
        self.r, self.plain, self.seen, self.p = r, only_plain, [], protocol

    def leaf(self):
        r = self.r
        k = r.randrange(12 if self.plain else 23)
        if k < 3:
            return r.choice((0, 1, -1, 255, 256, 65535, 65536, 2**31 - 1, -2**31, 2**31, 2**63 - 1, -2**63, 2**63, 2**64, -2**64, r.getrandbits(r.choice((70, 500, 1024, 1025, 2040, 3000))) * r.choice((1, -1))))
        if k < 6:
            return r.choice(("", "a", "bytes", "tuple", "é", "\u4e16", "\U0001f600", "a\nb\\u0041\"'", "\0", "\ud800", "x" * 255, "y" * 256, "z" * 300, "w%d" % r.randrange(50)))
        if k < 8:
            return r.choice((0.0, -0.0, 1.5, 1e300, 5e-324, 0.1, float("inf"), float("-inf"), float("nan"), r.random()))
        if k == 8:
            return r.choice((None, True, False))
        if k == 9:
            return r.choice((b"", b"\0\xff", bytes(r.randrange(256) for _ in range(r.randrange(200))), b"q" * 64, b"q" * 65))
        if k == 10:
            return r.choice(((), (1,), (1, 2), (1, 2, 3), (1, 2, 3, 4), (None, ("x", (2.5,)))))
        if k == 11:
            return frozenset(r.sample(range(100), r.randrange(4)))
        if k == 12:
            return datetime.datetime(r.randrange(1, 9999), r.randrange(1, 13), r.randrange(1, 29), r.randrange(24), r.randrange(60), r.randrange(60), r.choice((0, 1, 999999)))
        if k == 13:
            return datetime.date(r.randrange(1, 9999), r.randrange(1, 13), r.randrange(1, 29))
        if k == 14:
            return datetime.time(r.randrange(24), r.randrange(60), r.randrange(60), r.choice((0, 5)))
        if k == 15:
            return datetime.timedelta(r.randrange(-999, 999), r.randrange(86400), r.randrange(10**6))
        if k == 16:
            return decimal.Decimal(r.choice(("1.50", "-0", "NaN", "sNaN12", "Infinity", "1E+400", "0.1")))
        if k == 17:
            return fractions.Fraction(r.randrange(-99, 99), r.randrange(1, 99))
        if k == 18:
            return complex(r.random(), -1.0)
        if k == 19:
            return r.choice((int, Plain, function, collections.OrderedDict, len.__class__ and Colour))
        if k == 20:
            return bytearray(b"ab\xff" * r.randrange(40))
        if k == 21 and numpy:
            t = r.choice(("<f8", "<f4", "<i4", "<u8", "|i1", "|b1", ">i2", "<c16", "<f2"))
            a = numpy.arange(24).astype(t).reshape(r.choice(((24,), (4, 6), (2, 3, 4), (0, 3), ())) if 0 else r.choice(((24,), (4, 6), (2, 3, 4))))
            return r.choice((a, numpy.asfortranarray(a), a[..., :0], a[::2]))
        if k == 22 and numpy:
            return r.choice((numpy.float64(1.25), numpy.float32("nan"), numpy.int8(-3), numpy.uint64(2**64 - 1), numpy.bool_(True)))
        return Colour.RED

    def key(self):
        while True:
            x = self.leaf()
            try:
                hash(x)
                if x == x and type(x) is not float:
                    return x
            except (TypeError, decimal.InvalidOperation):
                pass

    def one(self, deep):
        r = self.r
        if self.seen and r.random() < .12:
            return r.choice(self.seen)
        if deep <= 0 or r.random() < .35:
            return self.leaf()
        n = r.choice((0, 1, 1, 2, 3, 6))
        k = r.randrange(5 if self.plain else 16)
        if k < 2:
            o = []
        elif k < 4:
            o = {}
        elif k == 4:
            return tuple(self.one(deep - 1) for _ in range(n))
        else:
            o = (Plain, Slots, Both, MyList, MyDict, collections.OrderedDict, lambda: collections.defaultdict(list), collections.deque, State, Named if self.p >= 4 else State, set)[k - 5]()      # before protocol 4 Python writes a functools.partial instead
        self.seen.append(o)
        if isinstance(o, set):
            o |= {self.key() for _ in range(n)}
        elif isinstance(o, (list, collections.deque)):
            for _ in range(n):
                o.append(self.one(deep - 1))
        elif isinstance(o, dict):
            for _ in range(n):
                o[r.choice(("a", "b", "tuple", "k%d" % r.randrange(9))) if r.random() < .7 else self.key()] = self.one(deep - 1)
        elif isinstance(o, (Slots, Plain)):
            for _ in range(n):
                setattr(o, r.choice("ab"), self.one(deep - 1))
        if r.random() < .1 and not self.plain:
            return Made(o, 1)
        return o


def as_text(f, x):
    try:
        return f(x)
    except Exception as e:                                             # some of them cannot be written in an old protocol: that is Python's business
        if isinstance(e, (AssertionError, MemoryError)):
            raise
        return None


def random_ones(many, r):
    made = 0
    for k in range(many):
        seed = r.getrandbits(32)
        plain = k % 4 == 3
        o = Make(random.Random(seed), plain, k % 6).one(r.choice((1, 3, 5)))
        for p in ([None] if plain else [k % 6]):
            data = as_text(marshal.dumps if plain else lambda x: (pickle._dumps if k % 7 == 0 else pickle.dumps)(x, p), o)
            if data is None:
                continue
            made += 1
            try:
                compare(o, data, "marshal" if plain else "pickle", p)
                check(True, "")
            except Exception as e:
                check(False, "seed %d, %s %s: %s: %s" % (seed, "marshal" if plain else "pickle", p, type(e).__name__, e))
    print("random objects: %d" % made)


# ---------------------------------------------------------------- by hand

def refused(data, format, why, seconds=20):
    t = time.time()
    try:
        texts = bring(data, format)[0]
        check(False, "accepted: %s %r %s" % (format, data[:60], str(texts)[:200]))
    except (ValueError, RuntimeError, OSError, MemoryError, OverflowError) as e:
        check(why in str(e), "%s %r: %s" % (format, data[:40], e))
    check(time.time() - t < seconds, "%r: %.1f s" % (data[:30], time.time() - t))


class Evil:
    def __init__(self, f, *a):
        self.f, self.a = f, a

    def __reduce__(self):
        return self.f, self.a


def hostile():
    """what is known to take over programs that load pickles, and marshal. Each would leave the file `mark`"""
    mark = T + ".ran"
    import builtins
    import subprocess
    import types
    import webbrowser
    code = "open(%r, 'w').close()" % mark
    own = types.FunctionType(compile(code, "x", "exec"), {})
    bad = [Evil(os.system, "touch " + mark), Evil(builtins.exec, code), Evil(builtins.eval, code), Evil(subprocess.Popen, ["touch", mark]), Evil(builtins.open, mark, "w"), Evil(os.mkdir, mark),
           Evil(builtins.__import__, "antigravity"), Evil(webbrowser.open, "http://127.0.0.1:9/"), [Evil(getattr, Evil(builtins.__import__, "os"), "system")],
           Evil(collections.OrderedDict, [(1, Evil(os.mkdir, mark))]), Evil(marshal.loads, marshal.dumps(own.__code__)), Evil(pickle.loads, pickle.dumps(Evil(os.mkdir, mark)))]
    for x in bad:
        for p in range(6):
            texts, about, _ = bring(pickle.dumps(x, p), "pickle")
            check(about[0].get("names"), "names: %s" % about)
            check("call" in texts[0], texts[0])
    # by hand: a stack global, GLOBAL with a module of its own, INST, OBJ, EXT, BUILD with a state that sets __reduce__ or __class__
    raw = [b"cos\nmkdir\n(V" + mark.encode() + b"\ntR.", b"(V" + mark.encode() + b"\nios\nmkdir\n.", b"(cos\nmkdir\nV" + mark.encode() + b"\no.", b"\x80\x02\x82\x05)R.", b"\x80\x04\x8c\x02os\x8c\x05mkdir\x93\x8c" + bytes([len(mark)]) + mark.encode() + b"\x85R.",
           b"cbuiltins\nobject\n)\x81}(V__class__\ncos\nmkdir\nV__reduce__\ncos\nmkdir\nub.", b"cnumpy.core.multiarray\n_reconstruct\n(cos\nmkdir\n(I0\ntS'b'\ntR(I1\n(I1\ntcnumpy\ndtype\n(S'f8'\nI0\nI1\ntRI00\nS'12345678'\ntb."]
    for x in raw:
        texts, about, _ = bring(x, "pickle")
        check(len(texts) == 1, texts)
    check(not os.path.exists(mark), "SOMETHING RAN")
    check("antigravity" not in sys.modules, "something was imported")
    # methods: their instructions do not come in, neither as marshal nor inside of a pickle (cloudpickle gives them to CodeType)
    c = own.__code__
    for data, f in ((marshal.dumps(c), "marshal"), (b"ctypes\nCodeType\n" + pickle.dumps((0, 0, 0, 0, 1, 0, c.co_code, (None,), (), (), "f", "n", "n", 1, c.co_linetable, b""), 3)[2:-1] + b"R.", "pickle")):
        import warnings
        with warnings.catch_warnings(record=True) as w:
            warnings.simplefilter("always")
            texts, about, _ = bring(data, f)
        check(about[0]["instructions left out"] >= len(c.co_code) and len(w) == 1, about)
        check(c.co_code.hex() not in texts[0] and "code" in texts[0], texts[0])
        stored = open(T + ".vcol", "rb").read()
        check(c.co_code not in stored, "the instructions are in the file")
    # bombs: few bytes that want much, each with a limit of time
    refused(b"]" * 5_000_000 + b".", "pickle", "left over")
    deep = b"]" * 200_000 + b"a" * 199_999 + b"."
    t = time.time()
    texts = bring(deep, "pickle")[0]
    check(len(json.loads(texts[0])["nodes"]) > 190_000 and time.time() - t < 20, "a deep list: %.1f s" % (time.time() - t))
    laugh = b"(lp0\n" + b"".join(b"(l(g%d\ng%d\ng%d\ng%d\ng%d\ng%d\ng%d\ng%d\ng%d\ng%d\nep%d\n" % ((k,) * 10 + (k + 1,)) for k in range(60)) + b"."
    laugh = b"\x80\x02]q\x00" + b"".join(b"](" + b"h%c" % k * 10 + b"eq%c" % (k + 1) for k in range(60)) + b"\x85" * 0
    laugh += b"h\x3c" + b"q\x7f" + b"0" * 61 + b"."
    texts = bring(laugh, "pickle")[0]
    check(len(json.loads(texts[0])["nodes"]) <= 62, "a laugh of %d" % len(texts[0]))
    s = b"\x80\x02X" + struct.pack("<I", 100_000) + b"x" * 100_000 + b"q\x000](" + b"h\x00" * 300_000 + b"e."
    texts = bring(s, "pickle")[0]
    check(len(json.loads(texts[0])["nodes"]) == 2, "one long text, many times")
    refused(b"\x80\x04\x8d" + struct.pack("<Q", 2**62) + b"x.", "pickle", "more bytes than there are")
    refused(b"\x80\x04\x95" + struct.pack("<Q", 2**63) + b"N.", "pickle", "more values")
    refused(b"\x80\x02N\x8b" + struct.pack("<i", -1) + b".", "pickle", "more bytes than there are")
    t = time.time()                                                    # a state for one object again and again, over a long tuple
    x = b"cnumpy.core.multiarray\n_reconstruct\n(cnumpy\nndarray\ntRq\x000(" + b"K\x01" * 300_000 + b"tq\x010h\x00" + b"h\x01b" * 200_000 + b"."
    bring(x, "pickle")
    check(time.time() - t < 20, "states: %.1f s" % (time.time() - t))
    t = time.time()
    x = b"cnumpy.core.multiarray\nscalar\nq\x010cnumpy\ndtype\n(" + b"K\x01" * 300_000 + b"tRq\x000](" + b"h\x01h\x00C\x011\x86R" * 100_000 + b"e."
    bring(x, "pickle")
    check(time.time() - t < 20, "types: %.1f s" % (time.time() - t))
    refused(b"[" + struct.pack("<I", 2**31 - 1), "marshal", "more values than there are bytes")
    refused(b"l" + struct.pack("<i", -2**31), "marshal", "more bytes than there are")
    refused(b"\xa9\x01" * 5000 + b"N", "marshal", "deeper")
    refused(b"\xac\xed\0\5" + b"\x79" * 3_000_000, "java", "")
    refused(b"\xac\xed\0\5" + b"\x75\x72\0\2[J" + b"\0" * 8 + b"\2\0\0\x78\x70\x7f\xff\xff\xff", "java", "more bytes than there are")
    refused(b"\xac\xed\0\5" + (b"\x75\x72\0\1[" + b"\0" * 8 + b"\2\0\0\x78\x70\0\0\0\1") * 3, "java", "")
    refused(b"\xac\xed\0\5" + b"\x73\x72\0\1A" + b"\0" * 8 + b"\2\0\0\x78" + b"\x71\0\x7e\0\0", "java", "")      # a class above itself
    refused(b"\xff\x0fo" + b"\"\1ao" * 5000, "v8", "deeper")
    refused(b"\xff\x0fA\xff\xff\xff\xff\x0f", "v8", "more values")
    refused(b"\xff\x0fw\0", "v8", "exists only in its process")
    refused(b"\xf8" + b"\xff" * 8, "gob", "more bytes than there are")
    refused(b"\7\xff\x81\2\1\2\xff\x82\0" + b"\3\xff\x82\x7f", "gob", "")
    for f in ("pickle", "marshal", "java", "v8", "gob", "objects"):
        refused(b"", f, "no bytes")
    for x in (b"hello world, this is a text", b"PK\3\4" + b"\0" * 40, b"\1\2\3"):
        refused(x, "objects", "name the format")
    check(not os.path.exists(mark), "SOMETHING RAN")


def by_hand():
    a = [1]
    a.append(a)                                                        # circles
    d = {}
    d["me"] = d
    p = Plain()
    p.me = p
    s = [1, 2]
    for x in (a, d, p, [s, s], (s, s), {"tuple": [1]}, {"dict": 1}, [{"bytes": "00"}], {1: 2, "1": 3}, {None: 1}, {(1, 2): [3]}, [[]] * 3, "x" * 5000, ["x" * 5000] * 2, b"b" * 5000, [bytearray(9)] * 2, 5, None, function):
        for q in range(6):
            try:
                compare(x, pickle.dumps(x, q), "pickle", q)
                check(True, "")
            except AssertionError as e:
                check(False, "%s, protocol %d: %s" % (str(x)[:60], q, e))
    # more than one in a file, outside things, buffers, names of extensions, several states
    many = b"".join(pickle.dumps(x, k % 6) for k, x in enumerate(([1], {"a": 2}, "t")))
    check(len(bring(many, "pickle")[0]) == 3, "three in one file")

    class P(pickle.Pickler):
        def persistent_id(self, o):
            return ("storage", 7) if isinstance(o, Plain) else None
    import io
    for q in (1, 5):
        b = io.BytesIO()
        P(b, q).dump([Plain(), 3])
        g = json.loads(bring(b.getvalue(), "pickle")[0][0])
        check(g["nodes"][1]["kind"] == "outside" and "storage" in json.dumps(g), g)
    buffers = []
    if numpy:
        x = pickle.dumps(numpy.arange(9.), 5, buffer_callback=buffers.append)
        check("outside" in bring(x, "pickle")[0][0], "a buffer beside the pickle")
    copyreg.add_extension(__name__, "Plain", 300)
    check("copyreg.extension:300" in bring(pickle.dumps(Plain(), 2), "pickle")[0][0], "an extension")
    copyreg.remove_extension(__name__, "Plain", 300)
    # pickles of Python 2
    for x, want in ((b"(dp0\nS'a'\np1\nI1\nsS'b'\np2\nL22L\ns.", {"a": 1, "b": 22}), (b"\x80\x02U\x03abcq\0.", "abc"), (b"\x80\x02U\x02\xff\xfe.", {"bytes": "fffe"}), (b"S'\\x41\\101\\n\\''\n.", "AA\n'"), (b"I01\n.", True), (b"F1.5\n.", 1.5), (b"Vx\\u00e9\n.", "x\u00e9")):
        n = json.loads(bring(x, "pickle")[0][0])["nodes"][0]
        check(n.get("entries", n.get("value")) == want, "%r: %s" % (x, n))
    # a file of compiled Python, and code of real modules
    import importlib.util
    import warnings
    warnings.simplefilter("ignore")
    done = 0
    for m in ("json.decoder", "collections", "dataclasses", "argparse"):
        path = importlib.util.cache_from_source(importlib.util.find_spec(m).origin)
        try:
            data = open(path, "rb").read()
        except OSError:
            continue
        done += 1
        texts, about, _ = bring(data, "objects")
        names = set()

        def walk(c):
            names.add(c.co_qualname)
            for x in c.co_consts:
                if hasattr(x, "co_code"):
                    walk(x)
        code = marshal.loads(data[16:])
        walk(code)
        g = json.loads(texts[0])
        ids = {n["fields"]["id"] for n in g["nodes"] if n["kind"] == "code"}
        check(ids == names, "%s: %s" % (m, ids ^ names))
    print("compiled modules: %d" % done)
    # endings of names
    for end, data in ((".pkl", pickle.dumps([1])), (".pickle", pickle.dumps([1], 0))):
        with open(T + end, "wb") as f:
            f.write(data)
        check(VColio.from_graph(T + end, T + ".vcol").read_column("graph"), end)
        os.remove(T + end)


JAVA_LIST = bytes.fromhex("aced00057372" "00044c69737469c88a154016ae6802000249000576616c75654c00046e6578747400064c4c6973743b7870" "00000011" "7371007e0000" "00000013" "70" "71007e0003")
GOB_POINT = bytes.fromhex("1fff8103010105506f696e7401ff82000102010158010400010159010400000007ff82012c014200")


def published():
    """the examples in the descriptions of Java's and Go's formats"""
    g = [json.loads(x) for x in bring(JAVA_LIST, "objects")[0]]
    check(len(g) == 2 and g[0]["nodes"][0]["fields"] == {"value": 17, "next": None} and g[0]["nodes"][1]["fields"] == {"value": 19, "next": None} and len(g[0]["edges"]) == 1 and g[0]["nodes"][0]["class"] == "List", g)
    check(g[1]["nodes"] == [dict(g[0]["nodes"][1])], g[1])
    g = json.loads(bring(GOB_POINT, "gob")[0][0])
    check(g["nodes"][0]["class"] == "Point" and g["nodes"][0]["fields"] == {"X": 22, "Y": 33}, g)


def genuine():
    for name, (data, want) in SAMPLES.items():
        texts = [json.loads(x) for x in bring(base64.b64decode(data), name.rsplit(".", 1)[1])[0]]
        for row, node, cell, value in want:
            got = texts[row]["nodes"][node].get(cell)
            check(got == value, "%s, row %d, node %d, %s: %s" % (name, row, node, cell, json.dumps(got)[:300]))


def damaged(many, r):
    taken = ran = 0
    seeds = [("java", JAVA_LIST), ("gob", GOB_POINT)] + [("pickle", pickle.dumps(Make(random.Random(k), False, k % 4 + 2).one(4), k % 4 + 2)) for k in range(24)] + [("marshal", marshal.dumps(Make(random.Random(k), True).one(4))) for k in range(12)]
    seeds.append(("v8", bytes.fromhex("ff0f6f220161490222016249047b02")))
    seeds += [(name.rsplit(".", 1)[1], base64.b64decode(data)) for name, (data, _) in SAMPLES.items()]
    seeds = [(f, s) for f, s in seeds if len(s) < 20000]
    for k in range(many):
        f, s = seeds[k % len(seeds)]
        b = bytearray(s)
        how = r.randrange(4)
        if how == 0:
            del b[r.randrange(len(b) + 1):]
        elif how == 1:
            for _ in range(r.choice((1, 1, 2, 5))):
                b[r.randrange(len(b))] = r.choice((0, 1, 0x7F, 0x80, 0xFF, r.randrange(256)))
        elif how == 2:
            a = r.randrange(len(b))
            b[a:a + r.randrange(9)] = b""
        else:
            a, c = r.randrange(len(b)), r.randrange(len(b))
            b[c:c] = b[a:a + r.randrange(40)]
        ran += 1
        try:
            texts = bring(bytes(b), f)[0]
            for t in texts:
                json.loads(t)
            taken += 1
        except (ValueError, RuntimeError, OSError, MemoryError, OverflowError) as e:
            m = str(e)
            check(m and all(c >= " " or c == "\n" for c in m), "message %r" % m)
            check("own file" not in m, m)
    print("damaged: %d, still whole: %d" % (ran, taken))


def main():
    many = int(sys.argv[1]) if len(sys.argv) > 1 else 3000
    r = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
    import warnings
    warnings.simplefilter("ignore")
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    published()
    genuine()
    by_hand()
    if len(sys.argv) < 3 or sys.argv[2] == "1":
        hostile()
    random_ones(many, r)
    damaged(many, r)
    for f in (T + ".vcol", T + ".ran"):
        if os.path.exists(f):
            os.remove(f)
    print("objects: %d checks, %d failed; most memory %d MB" % (good + len(FAILED), len(FAILED), resource.getrusage(resource.RUSAGE_SELF).ru_maxrss // 1024))
    return bool(FAILED)


if __name__ == "__main__":
    sys.exit(main())
