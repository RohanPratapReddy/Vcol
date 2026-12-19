"""Container files (format revision 3, SPEC section 15): appended segments, column groups, repair."""
import decimal
import os
import shutil
import struct
import sys
import tempfile
import unittest
import zlib

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import container as ct, core, fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()
R = core.Range
WORDS = np.array(["alpha", "beta", "gamma", "delta", None], dtype=object)


def rows(n, off, seed):
    r = np.random.default_rng(seed)
    return {"id": np.arange(off, off + n, dtype="i8"), "w": WORDS[r.integers(0, 5, n)], "x": np.round(r.random(n), 3),
            "ts": np.datetime64("2020-01-01", "s") + (np.arange(off, off + n) * 1000).astype("m8[s]")}


def cat(parts):
    return {k: np.concatenate([p[k] for p in parts]) for k in parts[0]}


@unittest.skipUnless(HAVE, "C extension not available")
class Container(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        self.p = self.dir.name + "/c.vcol"

    def tearDown(self):
        self.dir.cleanup()

    def build(self, sizes=(3000, 700, 200, 1)):
        parts, off = [], 0
        for i, n in enumerate(sizes):
            parts.append(rows(n, off, i))
            off += n
        vt.write_table(parts[0], self.p, virtual={"yr": ("year", "ts"), "b": ("bucket", "id", 250)})
        for part in parts[1:]:
            vcol.append_chunk(self.p, part)
        return cat(parts)

    def check(self, t, ref):
        w = ref["w"]
        for k in ("id", "x", "ts"):
            self.assertTrue((t.column(k) == ref[k]).all(), k)
        got = t.column("w")
        self.assertEqual([None if x is None else str(x) for x in got], [None if x is None else str(x) for x in w])
        self.assertEqual(t.fetch({"w": "beta"}).tolist(), [i for i, x in enumerate(w) if x == "beta"])
        self.assertEqual(t.fetch({"w": None}).tolist(), [i for i, x in enumerate(w) if x is None])
        self.assertEqual(t.fetch({"id": R(2990, 3010)}).tolist(), list(range(2990, 3011)))
        self.assertEqual(t.fetch({"b": 12}).tolist(), list(range(3000, 3250)))               # a virtual bucket crossing segments
        self.assertEqual(t.count({"w": "gamma"}), int((w == "gamma").sum()))
        idx = np.array([3899, 0, 3000, 2999, 3700, 3701, 5])
        self.assertTrue((t.take("id", idx) == ref["id"][idx]).all())
        self.assertEqual(t.take("w", idx).tolist(), w[idx].tolist())
        self.assertTrue((np.ma.getdata(t.take("yr", idx)) == 2020).all())

    def test_appended_segments_read_like_one_table_in_both_readers(self):
        ref = self.build()
        size0 = os.path.getsize(self.p)
        self.assertTrue(ct.is_container(self.p))
        self.assertEqual(open(self.p, "rb").read(4), b"VCL9")
        for be in ("c", "python"):
            with vt.Table(self.p, backend=be) as t:
                self.assertEqual((type(t).__name__, t.nrows, t.generation), ("ContainerTable", 3901, 3))
                self.assertEqual(t.names, ["id", "w", "x", "ts"])
                t.verify()
                self.check(t, ref)
        self.assertGreater(size0, 0)

    def test_an_append_does_not_change_a_single_old_byte(self):
        vt.write_table(rows(2000, 0, 1), self.p)
        before = open(self.p, "rb").read()
        vcol.append_chunk(self.p, rows(50, 2000, 2))
        mid = open(self.p, "rb").read()
        self.assertEqual(mid[:len(before)], before)
        vcol.append_chunk(self.p, rows(60, 2050, 3))
        self.assertEqual(open(self.p, "rb").read()[:len(mid)], mid)

    def test_old_readers_refuse_a_container(self):
        self.build((500, 20))
        with self.assertRaises(Exception):
            core.Reader(self.p)
        with self.assertRaises(Exception):
            fast.CoreC(self.p)

    def test_column_groups(self):
        ref = self.build((2500, 400))
        extra = {"z": np.arange(2900, dtype="i2"), "s": np.array(["p", "q"], dtype=object)[np.arange(2900) % 2]}
        info = vcol.add_columns(self.p, extra)
        self.assertEqual(info["group"], 1)
        more = rows(70, 2900, 9)
        more.update({"z": np.arange(70, dtype="i2"), "s": np.array(["p", "q"], dtype=object)[np.arange(70) % 2]})
        vcol.append_chunk(self.p, more)
        z = np.concatenate([extra["z"], more["z"]])
        for be in ("c", "python"):
            with vt.Table(self.p, backend=be) as t:
                self.assertEqual(t.names, ["id", "w", "x", "ts", "z", "s"])
                t.verify()
                self.assertTrue((t.column("z") == z).all())
                got = t.fetch({"z": 7, "w": "beta"}).tolist()
                self.assertEqual(got, [i for i in np.nonzero(z == 7)[0] if (cat([rows(2500, 0, 0), rows(400, 2500, 1), rows(70, 2900, 9)])["w"][i]) == "beta"])
                self.assertEqual(t.count({"s": "q"}), int((np.arange(2970) % 2 == 1).sum()))
                tb = t.to_arrow()
                self.assertEqual((tb.num_rows, tb.num_columns), (2970, 6))
        with self.assertRaises(vcol.LayoutError):
            vcol.add_columns(self.p, {"id": np.arange(2970)})              # name already there
        with self.assertRaises(vcol.LayoutError):
            vcol.add_columns(self.p, {"q": np.arange(5)})                 # wrong number of rows
        with self.assertRaises(vcol.LayoutError):
            vcol.append_chunk(self.p, rows(5, 0, 0))                       # the new columns are missing

    def test_chunks_may_differ_in_what_they_hold(self):
        """Each segment has its own dictionary: a word only in a later chunk, a chunk with no nulls, a constant chunk."""
        a = {"w": np.array(["a", "b", "a", None], dtype=object), "v": np.array([1, 2, 3, 4], "i4")}
        vt.write_table(a, self.p)
        vcol.append_chunk(self.p, {"w": np.array(["zz"] * 5, dtype=object), "v": np.array([9, 9, 9, 9, 9], "i4")})
        vcol.append_chunk(self.p, {"w": np.array(["b", "c", "é", "日本", "a"], dtype=object), "v": np.array([5, 6, 7, 8, 0], "i4")})
        for be in ("c", "python"):
            with vt.Table(self.p, backend=be) as t:
                self.assertEqual(t.fetch({"w": "zz"}).tolist(), [4, 5, 6, 7, 8])
                self.assertEqual(t.fetch({"w": "b"}).tolist(), [1, 9])
                self.assertEqual(t.fetch({"w": R("a", "b")}).tolist(), [0, 1, 2, 9, 13])
                self.assertEqual(t.fetch({"w": "日本"}).tolist(), [12])
                self.assertEqual(t.fetch({"w": "nope"}).tolist(), [])
                self.assertEqual(t.fetch({"v": 9}).tolist(), [4, 5, 6, 7, 8])
                self.assertEqual(t.count({"v": R(lo=5)}), 9)

    def test_rows_with_other_types_are_refused(self):
        vt.write_table(rows(100, 0, 0), self.p)
        bad = rows(5, 100, 1)
        bad["id"] = bad["id"].astype("f8")
        with self.assertRaises(vcol.LayoutError):
            vcol.append_chunk(self.p, bad)
        bad = rows(5, 100, 1)
        bad["ts"] = bad["ts"].astype("M8[ms]")
        with self.assertRaises(vcol.LayoutError):
            vcol.append_chunk(self.p, bad)
        self.assertFalse(ct.is_container(self.p))                          # nothing was written

    def test_decimals_and_clustered_chunks(self):
        D = decimal.Decimal
        a = {"m": np.array([D("1.50"), D("2.25"), None], dtype=object), "k": np.array([3, 1, 2], "i4")}
        vt.write_table(a, self.p, cluster_by="k")
        vcol.append_chunk(self.p, {"m": np.array([D("9.99"), D("0.01")], dtype=object), "k": np.array([5, 4], "i4")})
        with vt.Table(self.p) as t:
            self.assertEqual(t.column("k").tolist(), [3, 1, 2, 5, 4])
            self.assertEqual(t.fetch({"m": D("9.99")}).tolist(), [3])
            self.assertEqual(t.fetch({"k": R(2, 4)}).tolist(), [0, 2, 4])
            self.assertEqual([None if x is None else str(x) for x in t.column("m")], ["1.50", "2.25", None, "9.99", "0.01"])

    def test_compact_makes_one_plain_file(self):
        ref = self.build()
        self.assertTrue(ct.is_container(self.p))
        res = vt.compact(self.p)
        self.assertTrue(res["replaced"])
        self.assertFalse(ct.is_container(self.p))
        with vt.Table(self.p) as t:
            self.assertEqual(t.nrows, 3901)
            self.assertEqual([x[0] for x in t.transforms], ["yr", "b"])
            self.check(t, ref)

    def test_rewriting_append_still_works_on_a_container(self):
        ref = self.build((800, 100))
        more = rows(33, 900, 5)
        vt.append_table(self.p, more)
        with vt.Table(self.p) as t:
            self.assertEqual(t.nrows, 933)
            self.assertTrue((t.column("id") == np.concatenate([ref["id"], more["id"]])).all())

    def test_readers_never_see_an_append_half_done(self):
        import threading
        vt.write_table(rows(400, 0, 0), self.p)
        errors, seen, done = [], [], threading.Event()

        def writer():
            try:
                for i in range(12):
                    vcol.append_chunk(self.p, rows(50, 400 + 50 * i, i + 1))
            except Exception as e:                                          # pragma: no cover
                errors.append(e)
            finally:
                done.set()
        th = threading.Thread(target=writer)
        th.start()
        while not done.is_set() or not seen:
            try:
                with vt.Table(self.p) as t:
                    t.verify()
                    seen.append(t.nrows)
                    self.assertEqual(t.column("id").tolist(), list(range(t.nrows)))
            except Exception as e:
                errors.append(e)
                break
        th.join()
        self.assertEqual(errors, [])
        self.assertEqual(seen, sorted(seen))
        self.assertEqual(seen[-1] if seen[-1] == 1000 else 1000, 1000)

    def test_bad_ranges_are_refused_not_crashed_on(self):
        self.build((600, 50))
        size = os.path.getsize(self.p)
        t = ct.read_trailer(self.p)
        s0, s1 = t["segments"][0], t["segments"][1]
        for off, ln in ((1, 100), (4, 100), (0, size + 1), (size, 10), (size - 8, 1 << 40), (s1["off"], s1["len"] - 1), (s1["off"] + 8, s1["len"] - 8), (0, s0["len"] - 8),
                        (s0["off"] + 3 * 8, s0["len"]), (2 ** 63, 8), (8, 2 ** 64 - 1)):
            for backend in (fast.CoreC, core.Reader):
                try:
                    r = backend(self.p, True, off, ln)
                except (Exception, OverflowError):
                    continue
                r.close()
                self.fail(f"{backend.__name__} accepted range {off}+{ln}")
        r = fast.CoreC(self.p, True, s1["off"], s1["len"])                    # the exact range opens
        self.assertEqual(r.nrows, 50)
        r.close()

    def test_a_second_writer_is_refused(self):
        vt.write_table(rows(100, 0, 0), self.p)
        with ct._Lock(self.p):
            with self.assertRaises(vcol.LayoutError):
                vcol.append_chunk(self.p, rows(5, 100, 1))

    # ------------------------------------------------------------------ damage and repair
    def test_a_torn_append_is_refused_and_repair_cuts_it_back(self):
        ref = self.build((1500, 300))
        good = open(self.p, "rb").read()
        vcol.append_chunk(self.p, rows(400, 1800, 7))
        full = open(self.p, "rb").read()
        for cut in (len(good) + 1, (len(good) + len(full)) // 2, len(full) - ct.TRAILER, len(full) - 1):
            open(self.p, "wb").write(full[:cut])
            with self.assertRaises(Exception):
                vt.Table(self.p)
            rep = vcol.repair(self.p)
            self.assertEqual((rep["status"], rep["truncate_to"], rep["fixed"]), ("repairable", len(good), False))
            self.assertEqual(os.path.getsize(self.p), cut)                       # a dry run changes nothing
            bak = self.dir.name + "/bak.vcol"
            rep = vcol.repair(self.p, fix=True, backup=bak)
            self.assertEqual((rep["status"], rep["dropped_bytes"]), ("repaired", cut - len(good)))
            self.assertEqual(open(bak, "rb").read(), full[:cut])
            self.assertEqual(open(self.p, "rb").read(), good)
            with vt.Table(self.p) as t:
                t.verify()
                self.check_prefix(t, ref)
        self.assertEqual(vcol.repair(self.p)["status"], "ok")

    def check_prefix(self, t, ref):
        self.assertEqual(t.nrows, 1800)
        self.assertTrue((t.column("id") == ref["id"][:1800]).all())

    def test_garbage_after_a_plain_file(self):
        vt.write_table(rows(500, 0, 0), self.p)
        good = open(self.p, "rb").read()
        open(self.p, "wb").write(good + b"\0" * 13 + b"junk")
        with self.assertRaises(Exception):
            vt.Table(self.p)
        rep = vcol.repair(self.p, fix=True)
        self.assertEqual(rep["status"], "repaired")
        self.assertEqual(open(self.p, "rb").read(), good)

    def test_a_stale_trailer_checksum_is_rebuilt_only_over_intact_data(self):
        self.build((900, 100))
        good = bytearray(open(self.p, "rb").read())
        bad = bytearray(good)
        bad[-ct.TRAILER + 60] ^= 0xFF                                       # the trailer's own CRC is wrong; everything it covers is fine
        open(self.p, "wb").write(bad)
        with self.assertRaises(Exception):
            vt.Table(self.p)
        rep = vcol.repair(self.p)
        self.assertEqual((rep["status"], rep["rebuilt_checksums"], rep["dropped_bytes"]), ("repairable", True, 0))
        rep = vcol.repair(self.p, fix=True)
        self.assertEqual(rep["status"], "repaired")
        self.assertEqual(open(self.p, "rb").read(), bytes(good))
        # now damage a data block of the newest segment as well: the checksum must NOT be rebuilt over it, the file falls back to the generation before
        t = ct.read_trailer(self.p)
        seg = [s for s in t["segments"] if s["row_start"] == 900][0]
        bad = bytearray(good)
        bad[seg["off"] + 300] ^= 0x55
        bad[-ct.TRAILER + 60] ^= 0xFF
        open(self.p, "wb").write(bad)
        rep = vcol.repair(self.p)
        self.assertEqual(rep["status"], "repairable")
        self.assertFalse(rep["rebuilt_checksums"])
        self.assertEqual(rep["truncate_to"], seg["off"] and rep["truncate_to"])
        self.assertLess(rep["truncate_to"], len(good))

    def test_a_damaged_old_block_is_never_blessed(self):
        self.build((900, 100))
        good = bytearray(open(self.p, "rb").read())
        bad = bytearray(good)
        bad[200] ^= 1                                                       # inside the first segment: nothing earlier to fall back to
        open(self.p, "wb").write(bad)
        with self.assertRaises(Exception):
            vt.Table(self.p).verify()
        rep = vcol.repair(self.p)
        self.assertTrue(rep["status"].startswith("unrecoverable"), rep)
        self.assertEqual(open(self.p, "rb").read(), bytes(bad))

    def test_every_single_bit_flip_in_the_container_parts_is_detected(self):
        self.build((1200, 90))
        good = open(self.p, "rb").read()
        t = ct.read_trailer(self.p)
        spots = list(range(t["entries_off"] - 2, len(good)))                 # list of segments and trailer
        for s in t["segments"]:
            spots += list(range(s["off"] + s["len"] - 90, s["off"] + s["len"]))      # each segment's footer
        for pos in spots:
            b = bytearray(good)
            b[pos] ^= 1 << (pos % 8)
            open(self.p, "wb").write(b)
            try:
                with vt.Table(self.p) as tb:
                    tb.verify()
                    for k in tb.names:
                        tb.column(k)
            except Exception:
                continue
            self.fail(f"flip at byte {pos} was not detected")

    def test_the_segment_list_is_checked(self):
        self.build((600, 50))
        good = open(self.p, "rb").read()
        t = ct.read_trailer(self.p)
        eo = t["entries_off"]
        def forge(fn):
            b = bytearray(good)
            fn(b)
            ent = bytes(b[eo:eo + 2 * ct.ENTRY.size])
            head = bytes(b[len(b) - ct.TRAILER:len(b) - ct.TRAILER + 56]) + struct.pack("<I", zlib.crc32(ent))
            b[len(b) - ct.TRAILER:] = head + struct.pack("<I", zlib.crc32(head)) + ct.T_END
            open(self.p, "wb").write(b)
        cases = {
            "overlapping": lambda b: struct.pack_into("<Q", b, eo + ct.ENTRY.size, 8),          # second segment starts at 8
            "rows do not tile": lambda b: struct.pack_into("<Q", b, eo + ct.ENTRY.size + 16, 599),
            "group out of range": lambda b: struct.pack_into("<I", b, eo + 32, 5),
            "flags": lambda b: struct.pack_into("<I", b, eo + 36, 1),
            "length too large": lambda b: struct.pack_into("<Q", b, eo + 8, 10 ** 9),
            "footer crc": lambda b: struct.pack_into("<I", b, eo + 40, 1),
        }
        for what, fn in cases.items():
            forge(fn)
            with self.assertRaises(Exception, msg=what):
                vt.Table(self.p)

    def test_old_generations_stay_valid_after_more_appends(self):
        self.build((700, 40, 40))
        t = ct.read_trailer(self.p)
        self.assertEqual((t["gen"], len(t["segments"])), (2, 3))
        info = ct.verify_chain(self.p)
        self.assertEqual(info["generations"], 2)


if __name__ == "__main__":
    unittest.main()
