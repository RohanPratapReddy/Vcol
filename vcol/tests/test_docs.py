"""Document store: exact documents back, lookups by key and field, YAML, damaged input."""
import ctypes as C
import importlib.util
import json
import os
import random
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import docs, gsrvq  # noqa: E402

from vcol import _native  # noqa: E402

BUILT = _native.find("_gsrvq", "_v4") is not None


def value(r, depth=0):
    kind = r.randrange(9 if depth < 4 else 7)
    if kind == 0:
        return None
    if kind == 1:
        return r.random() < 0.5
    if kind == 2:
        return r.choice((0, -1, 7, 10**18 - 1, -(10**18 - 1), 2**63, -(2**70), r.randrange(-1000, 1000)))
    if kind == 3:
        return r.choice((0.0, -0.0, 1.5, 1e300, -2.5e-9, 3.0))
    if kind in (4, 5, 6):
        return r.choice(("", "a", "line\nbreak", 'quote " and \\ back', "é中🙂", "\u0000\u001f", "x" * 300))
    if kind == 7:
        return [value(r, depth + 1) for _ in range(r.randrange(5))]
    return {r.choice(("a", "b", "c d", "é", 'q"k', "", "items")): value(r, depth + 1) for _ in range(r.randrange(5))}


def people(n):
    return [{"_id": "u%05d" % i, "age": i % 70, "tags": ["t%d" % (i % 3)] * (i % 4),
             "address": {"city": "city%d" % (i % 9), "zip": 10000 + i}, "note": None if i % 5 else "n%d" % i} for i in range(n)]


def same(a, b):
    return json.dumps(a) == json.dumps(b)  # types, key order, -0.0


@unittest.skipUnless(BUILT, "codec library not built (make gs)")
class Store(unittest.TestCase):
    def test_every_json_shape_comes_back(self):
        r = random.Random(1)
        rows = [value(r) for _ in range(3000)]
        for chunk_rows in (1, 7, 1000):
            with docs.Documents(docs.build(rows, chunk_rows=chunk_rows)) as got:
                self.assertEqual(len(got), 3000)
                self.assertTrue(same(list(got), rows))
                for i in (0, 1, 999, 1000, 2999):
                    self.assertTrue(same(got.get(i), rows[i]))

    def test_get_by_key_and_field(self):
        rows = people(5000)
        data = docs.build(rows, key="_id", partitions=8, chunk_rows=100)
        got = docs.Documents(data)
        self.assertEqual((got.key, got.partitions, len(got)), ("_id", 8, 5000))
        for row in random.Random(2).sample(rows, 200):
            self.assertTrue(same(got.get(row["_id"]), row))
            self.assertEqual(got.get(row["_id"], "address"), row["address"])
            self.assertEqual(got.get(row["_id"], "note"), row["note"])
        for missing in ("u99999", 3, ""):
            with self.assertRaises(KeyError):
                got.get(missing)
        with self.assertRaises(KeyError):
            got.get("u00001", "nothing")
        self.assertEqual(sorted(d["_id"] for d in got), [p["_id"] for p in rows])
        self.assertLess(len(data), len("\n".join(map(json.dumps, rows))) // 6)

    def test_integer_keys_and_optional_fields(self):
        rows = [{"id": i, **({"extra": {"deep": [[i]]}} if i % 3 == 0 else {})} for i in range(1000)]
        got = docs.Documents(docs.build(rows, key="id", chunk_rows=64))
        self.assertEqual(got.get(999), rows[999])
        self.assertEqual(got.get(999, "extra"), {"deep": [[999]]})
        with self.assertRaises(KeyError):
            got.get(1, "extra")

    def test_bad_documents(self):
        for rows, kw in (([{"id": 1}, {"id": 1}], {"key": "id"}), ([{"a": 1}], {"key": "id"}), ([{"id": [1]}], {"key": "id"})):
            with self.assertRaises(ValueError):
                docs.build(rows, **kw)
        with self.assertRaises(ValueError):
            docs.build([float("nan")])
        deep = []
        for _ in range(100):
            deep = [deep]
        with self.assertRaises(ValueError):
            docs.build([deep])

    def test_parser_rejects_what_is_not_json(self):
        lib = docs._load()
        for text in (b"", b"{", b"[1,]", b"01", b"1.", b'"a', b'"\\x"', b"tru", b"{a:1}", b'{"a":1,}', b"1 2", b"\x00"):
            out, n, bad = C.POINTER(C.c_uint8)(), C.c_size_t(), C.c_uint64()
            rc = lib.vdoc_build(text, (C.c_uint64 * 1)(len(text)), 1, b"", 0, 1, 10, 2, 3, C.byref(out), C.byref(n), C.byref(bad))
            self.assertEqual(rc, -4, text)

    def test_damage(self):
        rows = people(200)
        good = docs.build(rows, key="_id", partitions=2, chunk_rows=50)
        r = random.Random(3)
        for bad in [b"", good[:39], good[:-1], good + b"x"] + [None] * 400:
            if bad is None:
                i = r.randrange(len(good))
                bad = good[:i] + bytes([good[i] ^ (1 << r.randrange(8))]) + good[i + 1:]
            try:
                got = docs.Documents(bad)
                self.assertTrue(same(got.get("u00007"), rows[7]))  # if it reads at all, it reads the right bytes
            except (ValueError, KeyError):
                pass

    @unittest.skipUnless(importlib.util.find_spec("yaml"), "PyYAML not installed")
    def test_yaml(self):
        got = docs.Documents(docs.from_yaml("- {id: a, n: 1, l: [x, y]}\n- id: b\n  nested: {deep: true}\n", key="id"))
        self.assertEqual(got.get("b"), {"id": "b", "nested": {"deep": True}})
        with self.assertRaises(ValueError):
            docs.from_yaml("when: 2026-01-01\n")


if __name__ == "__main__":
    unittest.main()
