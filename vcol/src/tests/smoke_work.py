"""Tasks of the installed package, for real machines (Windows: the library is a DLL there): what was started is done when the program ends."""
import os
import subprocess
import sys
import tempfile

import vcol
from vcol import VColio

CHILD = """
import sys, vcol
from vcol import VColio
t = VColio(sys.argv[1])
data = {"id": [0] * 1000}
for k in range(1, 21):
    data["id"][:] = [k] * 1000                  # changed at once: every task has its own copy
    vcol.submit(t.append, data) if k % 2 else t.later.append(data)
"""


def main():
    with tempfile.TemporaryDirectory(prefix="vcol_work_") as d:
        path = os.path.join(d, "a.vcol")
        VColio.create(path, {"id": [0] * 1000})
        subprocess.run([sys.executable, "-c", CHILD, path], check=True, timeout=120)
        t = VColio(path)
        got = list(t.read_column("id"))
        assert got == [k for k in range(21) for _ in range(1000)], (len(got), got[::1000])
        t.close()

        def bad():
            raise KeyError("mine")

        f = vcol.submit(bad)
        assert isinstance(f.exception(timeout=60), KeyError)
        assert vcol.submit(sum, [1, 2, 3]).result(timeout=60) == 6
        assert vcol.work("count", path).result(timeout=60) == 21000
        book = os.path.join(d, "book.xlsx")
        assert vcol.excel("export", path, to=book, count=3)["sheets"][0]["rows"] == 3
        assert len(vcol.excel("sheets", from_=book)) == 1
        assert vcol.excel("import", os.path.join(d, "book.vcol"), from_=book, table="t")["sheets"][0]["table"] == "t"
        many = os.path.join(d, "many.vcol")
        vcol.write_tables(many, {"orders": {"id": [1, 2], "total": [2.5, 7.0]}, "Orders": {"name": ["ann", None, "bob"]}})
        assert [(t["name"], t["rows"]) for t in vcol.tables(many)] == [("orders", 2), ("Orders", 3)]
        third = vcol.table_address(many, "third")
        vcol.VColio.create(third, {"x": [1, 2, 3]})
        with vcol.VColio(third) as one:
            one.append({"x": [4]})
            assert one.load()["x"] == [1, 2, 3, 4]
        assert vcol.history(many, "state") == {"on": False, "exists": False}
        said = vcol.dataset(many, "save", revision=0, objects=[{"number": 0, "kind": "summary", "name": "all_x", "text": {"table": "third", "formula": "=SUM([x])"}}])
        assert said == {"revision": 1, "numbers": [1], "reported": []}, said
        assert vcol.dataset(many, "get", number=1)["text"]["formula"] == "=SUM([x])" and vcol.dataset(many, check=True)["problems"] == []
        try:
            vcol.dataset(many, "drop", revision=0, numbers=[1])
            raise AssertionError("an old state was changed")
        except Exception as e:
            assert "revision 1" in str(e), e
        assert vcol.dataset(many, "drop", revision=1, numbers=[1]) == {"revision": 2} and vcol.dataset(many)["objects"] == []
        try:
            vcol.work("history", many, do="list").result()
            raise AssertionError("a list without a history")
        except vcol.VcolError as e:
            assert "has no history" in str(e), e
        assert vcol.history(many, "on", most=300)["index_bytes"] == 2
        assert vcol.tables(many, "add", "fourth", rows=[{"a": 1}])["rows"] == 1
        got = vcol.history(many, table="fourth", from_="2020-01-01")["entries"]
        assert len(got) == 1 and "create" in got[0]["changes"][0]["ops"], got
        vcol.tables(many, "rename", "fourth", to="fifth")
        vcol.tables(many, "drop", "orders")
        assert [["drop", "rename"][k] in e["ops"] for k, e in enumerate(vcol.history(many)["entries"][:2])] == [True, True], vcol.history(many)
        assert len(vcol.history(many, kind="drop", who=None)["entries"]) == 1
        assert vcol.history(many, "off")["on"] is False
        same = vcol.identity(many)
        assert len(same["uid"]) == 128 and same["kind"] == "data", same
        assert vcol.filelog(many, "on")["on"] and vcol.filelog(many, "discard")["exists"] is False
        assert vcol.descriptions(many, "save", revision=0, objects=[{"kind": "keep", "name": "k", "text": {"days": 3}}])["numbers"] == [1] and vcol.descriptions(many)["of"] == "versions"
        assert vcol.config(d, "check")["wrong"] == 0 and any(f["name"].startswith("many.") for f in vcol.config(many)["files"]), vcol.config(many)
        disk, note = os.path.join(d, "disk.vcol"), os.path.join(d, "note.md")
        vcol.FileSystem.make(disk)
        with vcol.FileSystem(disk) as fs:
            fs.folder("/notes")
            fs.keep_versions(5)
            fs.put("/notes/a.txt", b"hello")
            fs.put("/notes/a.txt", "hello again")
            fs.put("/notes/none", b"")
            fs.write("/notes/a.txt", 0, b"H")
            assert fs.read("/notes/a.txt") == b"Hello again" and fs.read("/notes/a.txt", 6, 3) == b"aga" and fs.read("/notes/none") == b""
            assert [e["name"] for e in fs.list("/notes")] == ["a.txt", "none"] and fs.stat("/notes/a.txt")["size"] == 11
            assert fs.read_version("/notes/a.txt", fs.versions("/notes/a.txt")[-1]["no"]).lower().startswith(b"hello")
            assert fs.git("state")["name"] == "Git", fs.git("state")
            assert "rust" in [x["name"] for x in fs.code("tools")] and fs.code("languages", "/notes")["languages"] == []
            try:
                fs.git("log", "/notes")
                raise AssertionError("a history where there is none")
            except vcol.VcolError:
                pass
        with open(note, "w") as f:
            f.write("# Title\n\nSome *text*.\n")
        assert vcol.view("kind", note)["kind"] == "markdown"
        v = vcol.view("open", note, change=True)["view"]
        assert "<em>text</em>" in str(vcol.view("ask", view=v, ask={"do": "html"}))
        vcol.view("close", view=v)
        v = vcol.view("open", disk, place="notes/a.txt", kind="text")["view"]
        assert vcol.view("ask", view=v, ask={"do": "find", "find": "again"}) and len(vcol.view("list")) == 1
        vcol.view("close", view=v)
        with open(os.path.join(d, "find.log"), "w") as f:
            f.write("a\nneedle 12\n")
        r = vcol.search("find", pattern=r"needle \d+", path=os.path.join(d, "find.log"))
        assert len(r["hits"]) == 1 and r["hits"][0]["line"] == 2, r
        assert vcol.office("state")["name"] == "LibreOffice" and vcol.ffmpeg("state")["name"] == "FFmpeg" and vcol.link("list") is not None
        box = os.path.join(d, "many.pkg.vcol")
        assert vcol.package("pack", what=[many], to=box)["files"] >= 2 and vcol.package("check", path=box)["wrong"] == 0
        assert "many.vcol" in [f["name"] for f in vcol.package("list", path=box)["files"]]
        assert vcol.nested("info", box)["use"] == "package" and vcol.nested("verify", box)["wrong"] == []
        name = vcol.nested("open", box, "many.vcol::third")["name"]
        with vcol.VColio(name) as inner:
            assert inner.load()["x"] == [1, 2, 3, 4]
        assert vcol.nested("close", name=name) is not None
        assert vcol.autosave(many)["on"] and vcol.autosave(many, after=5, every=0) == {**vcol.autosave(many), "after_ms": 5000, "every_ms": 0, "own": True, "kept": "file"} and vcol.autosave(many, "reset")["kept"] == "default"
        vcol.package("unpack", path=box, to=os.path.join(d, "out of it"))
        assert open(os.path.join(d, "out of it", "many.vcol"), "rb").read() == open(many, "rb").read()
        assert len(vcol.tables(many, "unpack", to=os.path.join(d, "apart"))["tables"]) == 3
        assert vcol.tables(many, "pack", files=[path], append=True)["tables"]
        assert [t["name"] for t in vcol.tables(many)][:3] == ["Orders", "third", "fifth"]
        goal = vcol.blocks({"do": "seek", "table": "third", "change": "rate", "parameters": {"rate": 1}, "of": {"formula": "=SUM([x])*rate"}, "goal": 25}, many)
        assert goal["found"] and abs(goal["value"] - 2.5) < 1e-9
        assert vcol.blocks({"do": "whatif", "table": "third", "parameters": {"rate": 1}, "rows": {"parameter": "rate", "values": [1, 2]}, "of": {"formula": "=SUM([x])*rate"}}, many)["cells"] == [[10], [20]]
        assert vcol.blocks({"table": "third", "formats": [{"where": "=[x]>2", "style": {"bold": True}}]}, many)["formats"][0]["rows"] == [2, 3]
        got = vcol.blocks({"do": "run", "table": "third", "steps": [{"do": "formula", "name": "y", "formula": "=[x]*2"}]}, many)
        assert "8" in str(got), got
        assert vcol.work("read", many, table="Orders").result()["rows"] == 3
        cut = os.path.join(d, "cut.ptn.lku")
        few = [{"id": k, "kind": "ab"[k % 2], "x": k / 2} for k in range(10)]
        assert vcol.partitions("write", cut, "t", rows=few, split={"by": "value", "column": "kind"}, column_sets=[["id", "kind"]])["rows"] == 10
        assert vcol.partitions("append", cut, "t", rows=[{"id": 10, "kind": "c", "x": 5}])["first_id"] == 10
        assert vcol.partitions("update", cut, "t", start=3, rows=[{"x": -1.5}])["rows"] == 1
        assert vcol.partitions("delete", cut, "t", ids=[0, 0, 9])["rows"] == 2
        got = vcol.partitions("read", cut, "t", ids=[10, 3, 9, 4])
        assert got["ids"] == [10, 3, 4] and got["data"][1] == {"id": 3, "kind": "b", "x": -1.5}, got
        assert vcol.partitions("export", cut, "t", to=os.path.join(d, "cut.vcol"))["rows"] == 9
        assert vcol.partitions("list", cut)["tables"][0]["columns"][2] == {"name": "x", "type": "f8", "set": 1}
        said = vcol.partitions("pack", cut, files=[many])["tables"]
        assert said[0]["id"] == 1 and vcol.partitions("read", cut, said[0]["name"])["rows"] == said[0]["rows"], said
        said = vcol.blocks({"do": "excel", "table": "third", "to": os.path.join(d, "looks.xlsx"), "formats": [{"where": "=[x]>2"}, {"kind": "bar", "column": "x"}]}, many)
        assert said["rows"] == 4 and all(f["live"] for f in said["formats"]), said
        with vcol.VColio.from_xlsx(book, os.path.join(d, "plain.vcol"), sheet=1) as t:
            t.to_xlsx(os.path.join(d, "again.xlsx"))
        assert vcol.blocks({"do": "run", "steps": [{"do": "group", "values": [{"do": "count"}]}]}, path)["rows"] == [[21000]] and len(vcol.blocks({"do": "catalog"})["functions"]) > 600
        assert -1 <= vcol.work_state()["card_use"] <= 100
        print("smoke_work: ok, card", vcol.work_state()["card_use"])


if __name__ == "__main__":
    main()
