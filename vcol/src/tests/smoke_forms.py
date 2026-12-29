"""Structs, enums, complex numbers, fractions, bytes, versions beside a file and permissions, with the installed package."""
import os
import shutil
import sys
import tempfile
from fractions import Fraction

import vcol
from vcol import VColio

ROWS = {
    "place": {"kind": "struct", "fields": {"x": "f8", "city": "text"}, "values": [{"x": 4.9, "city": "Amsterdam"}, None, {"x": -1.5, "city": None}]},
    "state": {"kind": "enum", "names": ["open", "paid", "sent"], "values": ["open", None, "sent"]},
    "z": [1 + 2j, None, complex(-0.0, 3)],
    "share": [Fraction(1, 3), None, Fraction(-6, 4)],
    "key": [b"\x01\x02", None, b""],
}
WANT = {"place": ROWS["place"]["values"], "state": ROWS["state"]["values"], "z": ROWS["z"], "share": ROWS["share"], "key": ROWS["key"]}


def refused(call, *args, **options):
    try:
        call(*args, **options)
    except Exception:
        return
    raise AssertionError("it was not refused")


def forms(d):
    p = os.path.join(d, "forms.vcol")
    VColio.create(p, ROWS)
    with VColio(p) as t:
        assert t.read_dict() == WANT, t.read_dict()
        assert list(t.read_column("place.x")) == [4.9, None, -1.5]
        t.verify()
    VColio(p).append({"place": {"kind": "struct", "fields": {"x": "f8", "city": "text"}, "values": [{"x": 1.0, "city": "Oslo"}]},
                      "state": {"kind": "enum", "names": ["open", "paid", "sent"], "values": ["paid"]}, "z": [5j], "share": [Fraction(2, 7)], "key": [b"k"]})
    with VColio(p) as t:
        got = t.read_dict()
        assert [got[c][3] for c in WANT] == [{"x": 1.0, "city": "Oslo"}, "paid", 5j, Fraction(2, 7), b"k"], got
        t.verify()
    # a name that is not in the list
    refused(VColio(p).append, {"place": {"kind": "struct", "fields": {"x": "f8", "city": "text"}, "values": [None]},
                               "state": {"kind": "enum", "names": ["open", "paid", "sent", "lost"], "values": ["lost"]}, "z": [0j], "share": [Fraction(1)], "key": [b""]})


def versions(d):
    p = os.path.join(d, "sales.vcol")
    VColio.create(p, {"id": [1, 2, 3], "price": [1.0, 2.0, 3.0]})
    assert not vcol.Versions.exist(p)
    v = vcol.Versions.init(p)
    assert vcol.Versions.exist(p) and v.find("main") == 1
    v.branch("dev")
    v.table("dev").append({"id": [4], "price": [4.5]})
    assert v.commit("one more", branch="dev")["changed"] and not v.commit("nothing", branch="dev")["changed"]
    assert VColio(p + "@dev").read_dict()["id"] == [1, 2, 3, 4] and VColio(p).read_dict()["id"] == [1, 2, 3]
    r = v.merge("dev", into="main")
    assert not r["waits"] and VColio(p).read_dict()["price"] == [1.0, 2.0, 3.0, 4.5], r
    assert v.verify()["bad"] == 0
    task = vcol.work("family", p, do="find", version="dev")
    assert task.result()["version"] == v.find("dev")


def permissions(d):
    p = os.path.join(d, "p.vcol")
    VColio.create(p, {"id": [1]}, permissions="append-only")
    VColio(p).append({"id": [2]})
    refused(VColio(p).delete, 0, 1)
    vcol.set_permissions(p, "readonly")
    refused(VColio(p).append, {"id": [3]})
    assert VColio(p).read_dict() == {"id": [1, 2]} and vcol.permissions(p)["name"] == "readonly"


def stranger(d):
    """An archive from somebody else, and packed tables that are signed or encrypted: through the locked process, when there is a program for it."""
    program = os.environ.get("VCOL_BOX") or shutil.which("vcol")
    if not program or sys.platform not in ("linux", "darwin"):
        print("  no program vcol: the locked process is not tried")
        return
    vcol.box_program(program)
    src, p = os.path.join(d, "src"), os.path.join(d, "a.vcol")
    os.makedirs(os.path.join(src, "sub"))
    body = bytes(range(256)) * 5000
    for name, b in ("sub/a.bin", body), ("b.txt", b"one\ntwo\n"):
        with open(os.path.join(src, name), "wb") as f:
            f.write(b)
    vcol.Archive.pack(src, p)
    with vcol.Archive(p, untrusted=True) as a:
        assert a.read("sub/a.bin") == body and a.read("sub/a.bin", 300, 1000) == body[300:1300] and a.read("b.txt", 0, 0) == b""
        assert a.stat("sub/a.bin")["size"] == len(body) and a.stat("sub")["kind"] == "folder"
        assert {e["path"] for e in a.list()} == {"b.txt", "sub", "sub/a.bin"} and [h["line"] for h in a.grep("two")] == [2]
        assert a.info()["sealed_by"] == "" and not a.test()["notes"]
        out = os.path.join(d, "out")
        assert a.unpack(out)["files"] == 2
        with open(os.path.join(out, "sub", "a.bin"), "rb") as f:
            assert f.read() == body
        refused(a.put, "c", b"x")
        refused(a.stat, "nothing")
    refused(vcol.Archive, p, untrusted=True, need_seal=True)
    refused(vcol.Archive, p, untrusted=True, write=True)
    refused(vcol.Archive, p, need_seal=True)
    vcol.box_program(None)


def main():
    with tempfile.TemporaryDirectory(prefix="vcol_forms_") as d:
        for test in forms, versions, permissions, stranger:
            test(d)
            print("  PASS ", test.__name__)


if __name__ == "__main__":
    main()
