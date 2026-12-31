"""What the pages of the five uses ask (Use 36, Term 37), over the real connection. app_use.py VCOL [TEST ..]"""
import sys
from app import *
import app


def used(answer, bytes_=False):
    if bytes_:
        return b"".join(one(one(a, 23, b""), 3, b"") for a in answer if one(a, 23) is not None)
    j = one(one(answer[-1], 10, b""), 2)
    return json.loads(j) if j else None


class Use:
    def __init__(self, page, of, path="", folder=0):
        self.p, self.of, self.path, self.folder = page, of, path, folder

    def __call__(self, do, to=None, data=None, bytes_=False, path=None, as_=None, **ask):      # to: a second file; as_: "to" in the question itself
        if as_ is not None:
            ask["to"] = as_
        f = [(1, self.of), (2, self.folder), (3, self.path), (4, json.dumps({"do": do, **ask, **({"path": path} if path is not None else {})}))]
        if to is not None:
            f += [(5, 0), (6, to)]
        if data is not None:
            f += [(7, data)]
        return used(self.p.ask(36, *f), bytes_)


def begin(d, **k):
    inside = os.path.join(d, "files")
    os.makedirs(inside, exist_ok=True)
    s = Service(inside, **k)
    return s, Page(s), lambda *n: os.path.join(inside, *n)


def put(name, b):
    with open(name, "wb") as f:
        f.write(b)


def files(d):
    s, p, at = begin(d)
    put(at("a.txt"), b"hello")
    put(os.path.join(d, "outside.txt"), b"outside")
    f = Use(p, "file", "a.txt")
    assert f("facts")["size"] == 5 and f("read", bytes_=True) == b"hello" and f("from") == {"foreign": False}
    n = Use(p, "file", "x/y/new.txt")
    assert n("write", data=b"abc", folders=True)["bytes"] == 3 and n("read", bytes_=True) == b"abc"
    refused(n, "write", data=b"x")
    n("write", data=b"later", replace=True)
    assert n("read", bytes_=True) == b"later"
    assert [x["path"] for x in Use(p, "file", "x")("below")] == ["y/new.txt"]
    for name in ("../outside.txt", os.path.join(d, "outside.txt"), "none", "x"):
        assert d not in str(refused(Use(p, "file", name), "read", bytes_=True))
    refused(Use(p, "file", "b.vcol"), "write", data=b"x")
    refused(f, "nothing")
    refused(f, "read of")
    big = os.urandom(5 << 20)
    put(at("big"), big)
    assert Use(p, "file", "big")("read", bytes_=True) == big
    s.end()


def archives(d):
    s, p, at = begin(d)
    os.makedirs(at("trip", "img"))
    want = {"a.txt": b"text\n" * 1000, "img/b.bin": os.urandom(300000), "img/c.txt": b"c"}
    for n, b in want.items():
        put(at("trip", n), b)
    a = Use(p, "archive", "t.vcol")
    a("pack", to="trip", prove=True)
    assert a("is") is True and Use(p, "fs", "t.vcol")("is") is False
    assert {x["path"] for x in a("list", depth=0) if x["kind"] == "file"} == set(want)
    assert a("read", name="img/b.bin", bytes_=True) == want["img/b.bin"]
    f = Use(p, "file", "t.vcol")
    assert f("read", inside="img/c.txt", bytes_=True) == b"c"
    assert f("same", to="trip/a.txt", inside="a.txt") is True and f("same", to="trip/img/c.txt", inside="a.txt") is False
    f("out", to="b.out", inside="img/b.bin")
    assert open(at("b.out"), "rb").read() == want["img/b.bin"]
    refused(f, "out", to="b.out", inside="img/b.bin")
    a("put", path="new.txt", data=b"new", mtime_ms=1700000000000)
    a("put", to="trip/a.txt", path="again.txt")
    assert a("read", name="new.txt", bytes_=True) == b"new" and a("read", name="again.txt", bytes_=True) == want["a.txt"]
    os.makedirs(at("out"))
    r = a("unpack", to="out/all")
    assert open(at("out", "all", "img", "b.bin"), "rb").read() == want["img/b.bin"], r
    a("remove", names=["img/b.bin"])
    size = os.path.getsize(at("t.vcol"))
    a("clean")
    assert os.path.getsize(at("t.vcol")) < size - 200000, (size, os.path.getsize(at("t.vcol")))
    assert a("read", name="again.txt", bytes_=True) == want["a.txt"]
    for bad in ({"handle": 1}, {"from": "/etc/passwd"}, {"seal_keys": ["/x"]}):
        refused(a, "list", **bad)
    s.end()


def disks(d):
    s, p, at = begin(d)
    f = Use(p, "fs", "office.vcol")
    f("make", mode="mask16", first="anna", keep=5)
    k = f("facts")
    assert f("is") is True and k["user"]["name"] == "anna" and k["mode"] == "mask16" and k["most"] == 5 and {u["name"] for u in k["users"]} >= {"anna"}, k
    f("folder", path="/notes", like="above")
    f("folder", path="/mine", like="me")
    f("write", path="/notes/a.txt", keep=True, data=b"one needle\n")
    f("write", path="/notes/a.txt", keep=True, data=b"two\nneedles\n")
    put(at("big.bin"), os.urandom(9 << 20))
    f("take", to="big.bin", path="/notes/big.bin")
    f("take", to="big.bin", path="/notes/big.bin")
    assert f("read", path="/notes/a.txt", bytes_=True) == b"two\nneedles\n" and f("read", path="/notes/big.bin", bytes_=True) == open(at("big.bin"), "rb").read()
    v = f("versions", path="/notes/a.txt")
    assert len(v) == 1 and f("version_read", path="/notes/a.txt", no=v[0]["no"], bytes_=True) == b"one needle\n", v
    l = {x["name"]: x for x in f("list", path="/", files=True)}
    assert l["notes"]["files"] == 2 and l["mine"]["files"] == 0 and l["notes"]["kind"] == "folder", l
    w = f("walk", path="/")
    assert {x["path"] for x in w} == {"/notes", "/mine", "/notes/a.txt", "/notes/big.bin"} and {x["path"] for x in f("walk", path="/notes", folders=False)} == {"/notes/a.txt", "/notes/big.bin"}
    r = f("find", text="needle", inside=True)
    assert [(h["path"], h["line"], h["text"]) for h in r["hits"]] == [("/notes/a.txt", 2, "needles")] and r["more"] is False, r
    assert [h["path"] for h in f("find", text="BIG")["hits"]] == ["/notes/big.bin"]
    k = f("facts")
    assert k["files"] == 2 and k["folders"] == 2 and k["bytes"] == (9 << 20) + 12 and k["older"] >= 11, k
    f("remove", path="/notes/big.bin")
    k = f("facts")
    assert k["files"] == 1 and k["size"] > 9 << 20, k
    f("clean")
    k = f("facts")
    assert k["size"] < 9 << 20 and k["user"]["name"] == "anna" and k["unused"] == 0, k
    who = f("user_add", name="ben", kind="user")["id"]
    f("as", user="ben")
    assert f("facts")["user"] == {"id": who, "name": "ben"}
    refused(f, "list", path="/mine", files=True)
    refused(f, "user_add", name="eve", kind="user")
    refused(f, "walk", path="/")
    refused(f, "read", path="/notes/a.txt", bytes_=True)
    f("close")
    assert "write" not in f("why", path="/notes/a.txt", who="ben")["rights"]
    assert f("owned", owner=f("facts")["user"]["id"])["files"] == 1
    assert f("why", path="/notes/a.txt")["rights"]
    os.makedirs(at("got"))
    r = f("out", to="got", paths=["/notes", "/nothing"])
    assert r["files"] == 1 and [n["path"] for n in r["notes"]] == ["/nothing"] and open(at("got", "notes", "a.txt"), "rb").read() == b"two\nneedles\n", r
    r = f("out", to="got", paths=["/notes"])
    assert r["files"] == 0 and len(r["notes"]) == 1, r
    assert f("trail", most=10) == {"on": False, "lines": []}
    for bad in ({"user": 1}, {"file": "/etc/passwd"}, {"handle": 1}):
        refused(f, "stat", path="/", **bad)
    for do in ("git", "open", "care", "nothing"):
        refused(f, do, file="x")
    # a folder of this computer
    os.makedirs(at("drive"))
    if not WIN and os.path.exists("/dev/fuse"):
        f("mount", to="drive", read_only=False, no_exec=True, allow_other=False, sync=False)
        m = f("mounts")
        assert [(x["folder"], x["file"], x["user"], x["mine"]) for x in m if x["mine"]] == [("files/drive", "office.vcol", "anna", True)] and d not in json.dumps(m), m
        assert open(at("drive", "notes", "a.txt"), "rb").read() == b"two\nneedles\n"
        with open(at("drive", "notes", "new.txt"), "w") as x:
            x.write("through the folder")
        assert f("read", path="/notes/new.txt", bytes_=True) == b"through the folder"
        with open(at("drive", "notes", "a.txt")) as x:
            refused(f, "unmount", folder="files/drive")
            x.read()
        f("unmount", folder="files/drive")
        assert not [x for x in f("mounts") if x["mine"]] and os.listdir(at("drive")) == []
        f("mount", to="drive", read_only=True, no_exec=True, allow_other=False, sync=False)      # the end of the service takes it off
    s.end()
    assert os.listdir(at("drive")) == []
    env = dict(os.environ, VCOL_AUDIT=os.path.join(d, "trail.log"))
    s, p, at = begin(d, env=env)
    f = Use(p, "fs", "office.vcol")
    f("log", what=["read", "change"])
    assert f("log")["what"] == ["read", "change"]
    f("read", path="/notes/a.txt", bytes_=True)
    f("as", user="ben")
    refused(f, "read", path="/mine/x", bytes_=True)
    refused(f, "trail", most=100)
    f("close")
    r = f("trail", most=100)
    assert r["on"] and any(x["what"] == "fs.read" and x["path"] == "/notes/a.txt" and x["result"] == "done" for x in r["lines"]) and any(x["who"] == "ben" and x["result"] == "refused" for x in r["lines"]), r
    assert abs(r["lines"][0]["at"] - time.time() * 1000) < 60000 and d not in json.dumps(r)
    s.end()


def versions(d):
    s, p, at = begin(d)
    run = lambda *a, ok=True: subprocess.run([VCOL, *a], check=ok, capture_output=True, text=True)

    def csv(name, rows):
        with open(at(name), "w") as x:
            x.write("id,city,x\n" + "".join("%d,%s,%s\n" % r for r in rows))
    csv("s.csv", [(1, "Rome", 2.5), (2, "Oslo", ""), (3, "Rome", 4)])
    run("import", at("s.csv"), at("s.vcol"))
    v = Use(p, "versions", "s.vcol")
    assert v("is") is False and v("lost") == {"lost": 0} and v("brief")["versions"] == 0 and v("brief")["sort"] == "dataset"
    refused(v, "list")
    v("init", note="first", author="anna")
    assert v("is") is True
    put_in = lambda *a: run("set", at("s.vcol"), *a, "-w", "id = 3", "-y")
    put_in("city=Bari", "x=5")
    b = v("brief")
    assert b["versions"] == 1 and b["note"] == "first" and b["changes"] >= 2, b
    assert v("status")["changed"] and d not in json.dumps(v("status"))
    assert v("cells", **{"from": 1}, work="", table="", database="") == {"city": 1, "x": 1}
    v("commit", note="second", author="ben")
    put_in("city=Kiel")
    v("commit", note="third", author="ben")
    l = v("list")
    assert [(x["version"], x["note"], x["author"]) for x in l] == [(3, "third", "ben"), (2, "second", "ben"), (1, "first", "anna")] and all("changes" in x and "labels" in x for x in l)
    t = v("tables", version=1)[0]["table"]
    assert v("tables", now=True)[0]["rows"] == 3
    r = v("rows", version=1, table=t, start=1, count=5)
    assert r == {"columns": ["id", "city", "x"], "rows": [[2, "Oslo", None], [3, "Rome", 4]]}, r
    assert v("rows", now=True, table=t, rows=[2, 0])["rows"] == [[3, "Kiel", 5], [1, "Rome", 2.5]]
    refused(v, "rows", version=1, table=t, rows=[3])
    c = {x["name"]: x for x in v("columns", version=1, table=t, database="")}
    assert c["x"] == {"name": "x", "type": "number", "rows": 3, "empty": 1, "different": 2, "least": 2.5, "most": 4, "sum": 6.5, "mean": 3.25}, c
    assert c["city"]["least"] == "Oslo" and c["city"]["sum"] is None and c["city"]["different"] == 2
    assert sorted((g["key"], g["sum"]) for g in v("groups", version=1, table=t, by="city", sum="x")) == [("Oslo", 0), ("Rome", 6.5)]
    w = v("who", version=3, table=t, column="city", row=2)
    assert w["value"] == "Kiel" and w["before"] == "Bari" and w["by"]["note"] == "third" and w["row_before"] == 2, w
    w = v("who", version=1, table=t, column="city", row=2)
    assert w["value"] == "Rome" and w["by"]["parent"] is None and "row_before" not in w, w
    assert v("count", table=t, where=[["city", "=", "Rome"]]) == [{"version": 3, "rows": 1}, {"version": 2, "rows": 1}, {"version": 1, "rows": 2}]
    r = v("proof", version=2)
    assert r["bad"] == 0 and len(r["sha256"]) == 64
    assert v("limits")["most_diffs"] == 16
    v("limits", most_diffs=7, most_percent=40)
    assert v("limits") == {"most_diffs": 7, "most_percent": 40}
    v("export", to="old.vcol", version=1)
    o = Use(p, "versions", "old.vcol")
    assert o("rows", now=True)["rows"][2] == [3, "Rome", 4]
    refused(v, "export", to="old.vcol", version=1)
    v("branch", name="trial", **{"from": "1"})
    w = v("work", branch="trial")
    assert w["folder"] == 0 and w["path"].startswith("s.versions/"), w
    assert Use(p, "versions", w["path"])("rows", now=True)["rows"][2][1] == "Rome"
    assert [x["name"] for x in v("branches")] == ["main", "trial"]
    refused(v, "tables", version=1, path="/etc/passwd")
    refused(v, "nothing")
    s.end()


def back(d):                             # something comes back from a version, and what was there is kept
    s, p, at = begin(d)
    run = lambda *a: subprocess.run([VCOL, *a], check=True, capture_output=True, text=True)
    # a table by itself
    with open(at("s.csv"), "w") as x:
        x.write("id,city\n" + "".join("%d,c%d\n" % (k, k) for k in range(100)))
    run("import", at("s.csv"), at("s.vcol"))
    v = Use(p, "versions", "s.vcol")
    v("init", note="first")
    first = v("rows", version=1, count=1000)
    run("rm", at("s.vcol"), "-w", "id < 10", "-y")
    run("set", at("s.vcol"), "city=new", "-w", "id = 50", "-y")
    now = v("rows", now=True, count=1000)
    n = v("bring_table", version=1, how="stays", dry=True)
    assert n["missing"] == 10 and n["changed"] == 1 and n["now"] == 90 and n["then"] == 100 and n["rows"][0] == [0, "c0"] and all(t["ok"] for t in n["tests"]), n
    assert v("rows", now=True, count=1000) == now and len(v("list")) == 1
    assert v("bring_table", version=1, how="stays", was="before", author="anna")["done"] == 10
    got = sorted(v("rows", now=True, count=1000)["rows"])
    assert got == sorted([[k, "new" if k == 50 else "c%d" % k] for k in range(100)])
    l = v("list")
    assert len(l) == 2 and l[0]["note"] == "before" and l[0]["author"] == "anna" and v("rows", version=2, count=1000) == now
    v("bring_table", version=1, how="beside", as_="s_old", was="b2")
    assert Use(p, "versions", "s_old.vcol")("rows", now=True, count=1000) == first
    refused(v, "bring_table", version=1, how="beside", as_="s_old", was="b3")
    refused(v, "bring_table", version=1, how="beside", as_="../s_old", was="b3")
    v("bring_table", version=1, how="back", was="b4")
    assert v("rows", now=True, count=1000) == first
    v("commit", note="as first")
    k = len(v("list"))
    v("bring", version=2, was="nothing new", note="second is back", author="ben")
    l = v("list")
    assert len(l) == k + 1 and l[0]["note"] == "second is back" and v("rows", now=True, count=1000) == now and not v("status")["changed"], l[0]
    # tables of a database
    p.open("d.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY, x TEXT); INSERT INTO t VALUES (1, 'one'), (2, 'two'), (3, 'three'); CREATE TABLE u (k INT); INSERT INTO u VALUES (7)", CHANGE)
    v = Use(p, "versions", "d.vcol")
    v("init", note="first")
    db = v("tables", version=1)[0]["database"]
    p.sql("DELETE FROM t WHERE id = 1; UPDATE t SET x = 'zwei' WHERE id = 2; INSERT INTO t VALUES (4, 'four'); INSERT INTO u VALUES (8)", CHANGE)
    n = v("bring_table", version=1, table="t", database=db, how="stays", dry=True)
    assert n["missing"] == 1 and n["changed"] == 2 and n["rows"] == [[1, "one"]], n
    v("bring_table", version=1, table="t", database=db, how="stays", was="b1")
    assert p.sql("SELECT id, x FROM t ORDER BY id") == [(1, "one"), (2, "zwei"), (3, "three"), (4, "four")]
    v("bring_table", version=1, table="t", database=db, how="beside", as_="t_old", was="b2")
    assert p.sql("SELECT id, x FROM t_old ORDER BY id") == [(1, "one"), (2, "two"), (3, "three")]
    refused(v, "bring_table", version=1, table="t", database=db, how="beside", as_="t_old", was="b3")
    v("bring_table", version=1, table="t", database=db, how="back", was="b3")
    assert p.sql("SELECT id, x FROM t ORDER BY id") == [(1, "one"), (2, "two"), (3, "three")] and p.sql("SELECT k FROM u ORDER BY k") == [(7,), (8,)]
    p.sql("ALTER TABLE t ADD COLUMN y INT", CHANGE)
    assert not all(t["ok"] for t in v("bring_table", version=1, table="t", database=db, how="stays", dry=True)["tests"])
    refused(v, "bring_table", version=1, table="t", database=db, how="stays", was="b4")
    v("bring", version=1, was="b5", note="all back")
    assert p.sql("SELECT id, x FROM t ORDER BY id") == [(1, "one"), (2, "two"), (3, "three")] and p.sql("SELECT k FROM u") == [(7,)]
    # a file system
    f = Use(p, "fs", "f.vcol")
    f("make", mode="linux", first="anna", keep=5)
    f("folder", path="/n", like="above")
    big = os.urandom(5 << 20)
    put(at("big"), big)
    f("write", path="/n/a.txt", data=b"a then")
    f("write", path="/n/b.txt", data=b"b then")
    f("take", to="big", path="/n/big")
    f("write", path="/c.txt", data=b"c then")
    v = Use(p, "versions", "f.vcol")
    assert v("brief")["sort"] == "fs"
    v("init", note="first")
    f("write", path="/n/a.txt", data=b"a now!!")
    f("remove", path="/n/big")
    f("remove", path="/n/b.txt")
    f("write", path="/n/new.txt", data=b"new")
    f("remove", path="/c.txt")
    old = {x["path"]: x for x in f("walk", path="/", at=1)}
    assert set(old) == {"/n", "/n/a.txt", "/n/b.txt", "/n/big", "/c.txt"}, old
    assert Use(p, "file", "f.vcol")("read", inside="@1:/n/a.txt", bytes_=True) == b"a then"
    r = v("bring_files", version=1, folder="/n", how="stays", rights=False, was="k1")
    assert r == {"done": 2, "notes": []}, r
    look = lambda n: f("read", path=n, bytes_=True)
    assert look("/n/big") == big and look("/n/b.txt") == b"b then" and look("/n/a.txt") == b"a now!!" and look("/n/new.txt") == b"new"
    refused(f, "read", path="/c.txt", bytes_=True)
    assert v("bring_files", version=1, folder="/n", how="both", rights=False, was="k2")["done"] == 1
    assert look("/n/a.txt") == b"a now!!" and [look(x["path"]) for x in f("walk", path="/n") if " of 20" in x["path"]] == [b"a then"]
    r = v("bring_files", version=1, folder="/", how="back", rights=True, was="k3")
    assert r == {"done": 2, "notes": []}, (r, old, f("walk", path="/"))
    assert look("/n/a.txt") == b"a then" and look("/c.txt") == b"c then" and any(f("version_read", path="/n/a.txt", no=x["no"], bytes_=True) == b"a now!!" for x in f("versions", path="/n/a.txt"))
    f("write", path="/n/a.txt", data=b"again")
    v("bring_file", version=1, path="/n/a.txt", as_="/n/a.txt", was="k4", author="anna")
    v("bring_file", version=1, path="/n/a.txt", as_="/n/a2.txt")
    assert look("/n/a.txt") == b"a then" == look("/n/a2.txt") and v("list")[0]["note"] == "k4"
    # an archive
    os.makedirs(at("trip"))
    put(at("trip", "a.txt"), b"in the archive")
    a = Use(p, "archive", "a.vcol")
    a("pack", to="trip")
    v = Use(p, "versions", "a.vcol")
    v("init", note="first")
    put(at("other"), b"replaced")
    a("put", to="other", path="a.txt", replace=True)
    assert a("read", name="a.txt", bytes_=True) == b"replaced" and a("read", name="a.txt", at=1, bytes_=True) == b"in the archive"
    v("bring_file", version=1, path="a.txt", as_="a.txt", was="k1")
    assert a("read", name="a.txt", bytes_=True) == b"in the archive"
    v("bring_file", version=1, path="a.txt", as_="sub/a of then.txt")
    assert a("read", name="sub/a of then.txt", bytes_=True) == b"in the archive"
    s.end()
    left = [n for r, _, l in os.walk(d) for n in l if "next" in n or ".new" in n or n.endswith((".tmp", ".wal"))]
    assert not left, left


TESTS = {f.__name__: f for f in (files, archives, disks, versions, back)}
if __name__ == "__main__":
    bad = 0
    for name in sys.argv[2:] or TESTS:
        with tempfile.TemporaryDirectory(prefix="vcol_use_", ignore_cleanup_errors=WIN) as d:
            t = time.monotonic()
            try:
                TESTS[name](os.path.realpath(d))
                print("  PASS  %s (%.1f s)" % (name, time.monotonic() - t), flush=True)
            except Exception:
                import traceback
                traceback.print_exc()
                print("  FAIL  %s" % name, flush=True)
                bad += 1
                for p in app.begun:
                    if p.poll() is None:
                        stop(p, KILL)
    sys.exit(bad != 0)
