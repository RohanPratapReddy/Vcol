"""What the pages of the five uses ask (Use 36, Term 37), over the real connection. app_use.py VCOL [TEST ..]"""
import glob, hashlib, math, sys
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


def tables(d):                           # tables and pages: looking, changing rows and columns
    s, p, at = begin(d)
    run = lambda *a: subprocess.run([VCOL, *a], check=True, capture_output=True, text=True).stdout
    sql = lambda q, db="main": run("sql", at("d.vcol"), "--db", db, q)
    with open(at("s.csv"), "w") as x:
        x.write("id,city,x,day\n1,Rome,2.5,2026-01-02\n2,Oslo,,2026-01-03\n3,Rome,4,\n")
    run("import", at("s.csv"), at("s.vcol"))
    # a plain file
    q, b = Use(p, "pages", "s.vcol"), Use(p, "blocks", "s.vcol")
    assert q("is") is True and Use(p, "pages", "s.csv")("is") is False
    f = q("facts")
    t = f["tables"][0]
    assert f["database"] is False and f["programs"] == [] and t["name"] == "s" and t["key"] == [] and t["fixed"] == "" and t["rows"] == 3 and t["database"] == "", f
    assert t["columns"] == [{"name": "id", "type": "number"}, {"name": "city", "type": "text"}, {"name": "x", "type": "number"}, {"name": "day", "type": "date"}], t
    rows = lambda u=q, t="s", **k: u("rows", table=t, count=1000, **k)["rows"]
    first = [[1, "Rome", 2.5, "2026-01-02"], [2, "Oslo", None, "2026-01-03"], [3, "Rome", 4, None]]
    assert rows() == first and rows(start=2) == first[2:]
    g = b("run", table="s", steps=[{"do": "formula", "name": "y", "formula": "=[x]*k"}], parameters={"k": 2}, total=True)
    assert g["total"] == 3 and [r[-1] for r in g["rows"]] == [5, 0, 8], g
    assert "ABS" in json.dumps(b("catalog")["functions"])
    refused(b, "run", table="s", path=at("s.vcol"))
    assert "other files" in str(refused(b, "run", table="s", tables={"other": {"path": at("s.vcol")}}, steps=[{"do": "lookup", "table": "other", "on": [["id", "id"]]}]))
    refused(b, "excel", table="s", as_=at("x.xlsx"))
    full = lambda r: dict(zip(("id", "city", "x", "day"), r))
    q("change", table="s", changes=[
        {"row": 1, "what": "changed", "old": full(first[1]), "now": {"x": 7.25, "city": None}},
        {"row": 0, "what": "gone", "old": full(first[0])},
        {"row": -1, "what": "new", "now": {"id": 9, "day": "2026-05-06"}}])
    now = [[2, None, 7.25, "2026-01-03"], [3, "Rome", 4, None], [9, None, None, "2026-05-06"]]
    assert rows() == now, rows()
    refused(q, "change", table="s", changes=[{"row": 0, "what": "changed", "old": full(first[1]), "now": {"x": 1}}])      # somebody was faster
    refused(q, "change", table="s", changes=[{"row": 0, "what": "changed", "old": full(now[0]), "now": {"x": "much"}}])
    refused(q, "change", table="s", changes=[{"row": 0, "what": "changed", "old": full(now[0]), "now": {"x": 1}}, {"row": -1, "what": "new", "now": {"nothing": 1}}])
    refused(q, "change", table="s", changes=[{"row": 7, "what": "gone", "old": full(now[0])}])
    assert rows() == now
    # columns of it
    q("column", what="add", table="s", column="note", after="id", type="text")
    assert [c["name"] for c in q("facts")["tables"][0]["columns"]] == ["id", "note", "city", "x", "day"] and rows()[0] == [2, None, None, 7.25, "2026-01-03"]
    refused(q, "column", what="add", table="s", column="note", type="text")
    q("column", what="type", table="s", column="id", type="text")
    assert rows()[1] == ["3", None, "Rome", 4, None] and q("facts")["tables"][0]["columns"][0] == {"name": "id", "type": "text"}
    refused(q, "column", what="type", table="s", column="city", type="number")
    assert rows()[1] == ["3", None, "Rome", 4, None]
    q("column", what="drop", table="s", column="note")
    n = q("save", revision=0, objects=[{"number": 0, "kind": "sheet", "name": "big", "text": {"table": "s", "steps": [{"do": "sort", "by": ["-x"]}]}}])["numbers"][0]
    q("column", what="rename", table="s", column="x", as_="worth")
    assert [c["name"] for c in q("facts")["tables"][0]["columns"]] == ["id", "city", "worth", "day"]
    assert q("get", number=n)["text"]["steps"][0]["by"] == ["-worth"] and q("list", check=True)["missing"] == []
    assert q("calc", table="s", name="twice", formula="=[worth]*2", way="values", dry=True)["sql"].startswith("SELECT")
    refused(q, "calc", table="s", name="twice", formula="=[worth]*2", way="kept")
    refused(q, "calc", table="s", name="twice", formula="=[nothing]*2", way="values")
    q("calc", table="s", name="twice", formula="=[worth]/SUM([worth])", way="values")
    assert abs(sum(r[-1] for r in rows()) - 1) < 1e-9
    left = [n for n in os.listdir(at()) if "tmp" in n or "new" in n]
    assert not left, left
    # it becomes a database
    q("database")
    assert q("facts")["database"] is True and len(rows()) == 3
    # a database with two that have a table of the same name
    run("init", at("d.vcol"))
    sql("CREATE TABLE sales (id INT PRIMARY KEY, day DATE, item TEXT NOT NULL, price DECIMAL(10,2) CHECK (price >= 0), n INT DEFAULT 1)")
    sql("INSERT INTO sales VALUES (1,'2026-01-02','tea',1.5,2),(2,'2026-01-03','cup',5,1),(3,NULL,'Tea',2.25,9)")
    sql("CREATE TABLE loose (a INT, b TEXT)")
    sql("INSERT INTO loose VALUES (1,'x'),(1,'x'),(2,'y')")
    run("db", at("d.vcol"), "create", "other")
    sql("CREATE TABLE sales (z INT)", "other")
    sql("INSERT INTO sales VALUES (7)", "other")
    sql("CREATE TABLE only_here (z INT)", "other")
    q, b = Use(p, "pages", "d.vcol"), Use(p, "blocks", "d.vcol")
    f = q("facts")
    assert f["database"] and [(t["database"], t["name"], t["key"]) for t in f["tables"]] == [("main", "sales", ["id"]), ("main", "loose", []), ("other", "sales", []), ("other", "only_here", [])], f
    assert len(rows(q, "sales")) == 3 and rows(q, "sales", database="other") == [[7]] and rows(q, "only_here") == [] and b("run", table="only_here")["rows"] == []
    c = lambda t, *l: q("change", table=t, changes=list(l))
    up = lambda k, old, now: {"row": k - 1, "what": "changed", "key": {"id": k}, "old": old, "now": now}
    c("sales", up(1, {"price": 1.5}, {"price": 1.75, "day": None}), {"row": 1, "what": "gone", "key": {"id": 2}}, {"row": -1, "what": "new", "now": {"id": 2, "item": "pot", "price": 10}}, {"row": -2, "what": "new", "now": {"id": 5, "item": "pan"}})
    want = [[1, None, "tea", 1.75, 2], [2, None, "pot", 10, 1], [3, None, "Tea", 2.25, 9], [5, None, "pan", None, 1]]
    assert sorted(rows(q, "sales")) == want, rows(q, "sales")
    for bad in ([up(1, {"price": 1.5}, {"price": 3})], [up(3, {"price": 2.25}, {"price": 3}), up(1, {"price": 1.75}, {"price": -3})], [up(1, {}, {"id": 2})], [up(8, {"price": 1}, {"price": 3})], [up(3, {"n": 9}, {"n": 8}), {"row": -1, "what": "new", "now": {"id": 77}}]):
        refused(c, "sales", *bad)
    assert sorted(rows(q, "sales")) == want
    c("loose", {"row": 1, "what": "changed", "old": {"a": 1, "b": "x"}, "now": {"b": "z"}}, {"row": 2, "what": "gone", "old": {"a": 2, "b": "y"}}, {"row": -1, "what": "new", "now": {"a": 4}})
    assert rows(q, "loose") == [[1, "x"], [1, "z"], [4, None]], rows(q, "loose")
    r = q("calc", table="sales", name="total", formula="=[price]*[n]", way="kept")
    assert "GENERATED" in r["sql"] and "b1." not in r["sql"], r
    assert {x[0]: x[-1] for x in rows(q, "sales")}[3] == 20.25
    q("calc", table="sales", name="again", formula='=IF([item]="tea",[price],0)', way="live")
    refused(q, "calc", table="sales", name="part", formula="=[price]/SUM([price])", way="kept")
    q("calc", table="sales", name="part", formula="=[price]/SUM([price])", way="values")
    assert abs(sum(x[-1] or 0 for x in rows(q, "sales")) - 1) < 1e-9
    q("column", what="add", table="sales", column="more", type="logical")
    q("column", what="rename", table="sales", column="more", as_="even more")
    q("column", what="type", table="sales", column="even more", type="text")
    q("column", what="drop", table="sales", column="again")
    assert [x["name"] for x in q("facts")["tables"][0]["columns"]] == ["id", "day", "item", "price", "n", "total", "part", "even more"]
    # inside an archive, and as one who may only read
    a = Use(p, "archive", "a.vcol")
    os.mkdir(at("in"))
    shutil.copy(at("d.vcol"), at("in", "deep.vcol"))
    a("pack", to="in")
    i = Use(p, "pages", "a.vcol")
    f = i("facts", inside="deep.vcol")
    assert len(f["tables"]) == 4 and "inside" in f["tables"][0]["fixed"], f
    assert len(i("rows", inside="deep.vcol", table="sales", start=1, count=2)["rows"]) == 2
    refused(i, "facts")
    run("perms", at("d.vcol"), "--set", "readonly")
    assert q("facts")["tables"][0]["fixed"]
    refused(q, "change", table="loose", changes=[{"row": -1, "what": "new", "now": {"a": 5}}])
    s.end()
    left = [n for r, _, l in os.walk(d) for n in l if n.endswith(".wal") or "in-" in n]
    assert not left, left


def flows(d):                            # rows from and to other files
    s, p, at = begin(d)
    run = lambda *a: subprocess.run([VCOL, *a], check=True, capture_output=True, text=True).stdout
    rows = lambda u, t, **k: u("rows", table=t, count=1000, **k)["rows"]
    kinds = lambda u, k=0: [c["type"] for c in u("facts")["tables"][k]["columns"]]
    put = lambda n, t: open(at(n), "w").write(t)
    put("s.csv", "name;when;much;code;gap\nanna;03.02.2024;1.234,50;007;n/a\nben;13.02.2024 9:05;-2,25;12;\ncid;-;3;x;4\n")
    c = Use(p, "pages", "s.csv")
    r = c("source")
    assert r["kind"] == "csv" and [x["type"] for x in r["sheets"][0]["columns"]] == ["text", "text", "text", "text", "text"] and r["sheets"][0]["rows"] == 3, r
    how = dict(header=True, dates="dmy", comma=True, empty=["n/a", "-"])
    r = c("source", **how)
    assert [x["type"] for x in r["sheets"][0]["columns"]] == ["text", "datetime", "number", "text", "number"], r
    want = [["anna", "2024-02-03T00:00:00", 1234.5, "007", None], ["ben", "2024-02-13T09:05:00", -2.25, "12", None], ["cid", None, 3, "x", 4]]
    look = c("source_rows", sheet="s.csv", count=6, **how)["rows"]
    assert [[str(v).replace(" ", "T") if k == 1 and v else v for k, v in enumerate(x)] for x in look] == want, look
    refused(c, "source", dates="ydm")
    n = Use(p, "pages", "new.vcol")
    assert n("import", tables=[{"sheet": "s.csv", "name": "new"}], to="s.csv", **how) == {"rows": 3}
    assert kinds(n) == ["text", "datetime", "number", "text", "number"] and [[str(v)[:19].replace(" ", "T") if k == 1 and v else v for k, v in enumerate(x)] for x in rows(n, "new")] == want, rows(n, "new")
    # a second table goes into it, and the first keeps its name
    put("t.csv", "a,b\n" + "".join("%d,w%d\n" % (k, k % 7) for k in range(150000)) + "x,\n")
    assert n("import", tables=[{"sheet": "t.csv", "name": "second one"}], to="t.csv") == {"rows": 150001}
    f = n("facts")
    assert [(t["name"], t["rows"]) for t in f["tables"]] == [("new", 3), ("second one", 150001)] and kinds(n, 1) == ["text", "text"], f
    assert n("rows", table="second one", start=149999, count=5)["rows"] == [["149999", "w%d" % (149999 % 7)], ["x", None]]
    was = open(at("new.vcol"), "rb").read()
    refused(n, "import", tables=[{"sheet": "t.csv", "name": "third"}, {"sheet": "t.csv", "name": "new"}], to="t.csv")
    assert open(at("new.vcol"), "rb").read() == was
    # typed by hand, and with no rows
    q = Use(p, "pages", "hand.vcol")
    cols = [{"name": "id", "type": "number"}, {"name": "on", "type": "date"}, {"name": "at", "type": "datetime"}, {"name": "ok", "type": "logical"}, {"name": "t", "type": "text"}]
    q("table_new", table="hand", columns=cols, data=json.dumps([[1, "2026-01-02", "2026-01-02 03:04:05", True, "x"], [2.5, None, None, None, None]]).encode())
    assert kinds(q) == [x["type"] for x in cols] and rows(q, "hand")[1] == [2.5, None, None, None, None] and rows(q, "hand")[0][:2] == [1, "2026-01-02"], rows(q, "hand")
    q("table_new", table="none", columns=cols, data=b"[]")
    assert [(t["name"], t["rows"]) for t in q("facts")["tables"]] == [("hand", 2), ("none", 0)]
    refused(q, "table_new", table="none", columns=cols, data=b"[]")
    refused(q, "table_new", table="bad", columns=cols, data=b"[[1]]")
    # into a database, and out of one
    run("init", at("d.vcol"))
    db = Use(p, "pages", "d.vcol")
    db("import", tables=[{"sheet": "hand", "name": "hand"}, {"sheet": "none", "name": "none"}], to="hand.vcol")
    db("import", tables=[{"sheet": "t.csv", "name": "big"}], to="t.csv")
    assert [(t["name"], t["rows"]) for t in db("facts")["tables"]] == [("hand", 2), ("none", 0), ("big", 150001)] and rows(db, "hand") == rows(q, "hand")
    refused(db, "import", tables=[{"sheet": "s.csv", "name": "more"}, {"sheet": "s.csv", "name": "big"}], to="s.csv")
    assert len(db("facts")["tables"]) == 3
    assert db("copy", table="hand", database="main", columns=["t", "id"], to="part.vcol") == {"rows": 2}
    assert rows(Use(p, "pages", "part.vcol"), "hand") == [["x", 1], [None, 2.5]], Use(p, "pages", "part.vcol")("facts")
    assert db("copy", sql="SELECT b, COUNT(*) AS n FROM big WHERE b IS NOT NULL GROUP BY b ORDER BY b", database="main", to="answer.vcol") == {"rows": 7}
    assert rows(Use(p, "pages", "answer.vcol"), "answer")[0][0] == "w0"
    refused(db, "copy", sql="DROP TABLE big", database="main", to="no.vcol")
    refused(db, "copy", sql="SELECT 1 AS x; DROP TABLE big", database="main", to="no.vcol")
    refused(db, "copy", table="big", to="hand.vcol")
    assert not os.path.exists(at("no.vcol")) and len(db("facts")["tables"]) == 3
    assert db("copy", table="big", database="main", into=True, to="part.vcol") == {"rows": 150001}
    assert [(t["name"], t["rows"]) for t in Use(p, "pages", "part.vcol")("facts")["tables"]] == [("hand", 2), ("big", 150001)]
    assert db("copy", to="all.vcol") == {"rows": 150003} and len(Use(p, "pages", "all.vcol")("facts")["tables"]) == 3
    assert q("copy", to="hand2.vcol") == {"rows": 2} and len(Use(p, "pages", "hand2.vcol")("facts")["tables"]) == 2
    # a version
    db("copy", table="hand", to="one.vcol")
    o = Use(p, "pages", "one.vcol")
    refused(Use(p, "versions", "one.vcol"), "init", note="first")      # its table has a name
    o("database")
    Use(p, "versions", "one.vcol")("init", note="first")
    o("change", table="hand", changes=[{"row": 0, "what": "changed", "old": {"id": 1}, "now": {"id": 77}}])
    assert [t["name"] for t in o("facts")["tables"]] == ["hand"], "its name is gone"
    assert o("copy", table="hand", version=1, to="then.vcol") == {"rows": 2}
    assert rows(Use(p, "pages", "then.vcol"), "hand")[0][0] == 1 and rows(o, "hand")[0][0] == 77
    # out to other programs, and back
    steps = [{"do": "filter", "where": {"column": "id", "is": "at_least", "value": 1}}, {"do": "formula", "name": "twice", "formula": "=[id]*k"}]
    for kind in ("csv", "jsonl", "parquet", "xlsx"):
        assert q("out", kind=kind, table="hand", steps=steps, parameters={"k": 2}, formats=[], to="o." + kind) == {"rows": 2}, kind
        o = Use(p, "pages", "o." + kind)
        r = o("source")
        assert r["kind"] == kind and r["sheets"][0]["rows"] == 2 and [x["name"] for x in r["sheets"][0]["columns"]] == ["id", "on", "at", "ok", "t", "twice"], (kind, r)
        if kind == "parquet":
            assert [x["type"] for x in r["sheets"][0]["columns"]] == ["number", "date", "datetime", "logical", "text", "number"], r
        x = Use(p, "pages", "back-%s.vcol" % kind)
        x("import", tables=[{"sheet": r["sheets"][0]["name"], "name": "z"}], to="o." + kind)
        g = rows(x, "z")
        assert g[0][0] == 1 and g[0][1] == "2026-01-02" and g[0][3] in (True, "true") and g[0][5] == 2 and g[1][0] == 2.5 and g[1][5] == 5, (kind, g)
        refused(q, "out", kind=kind, table="hand", to="o." + kind)
        q("out", kind=kind, table="none", to="e." + kind)
    refused(q, "out", kind="csv", table="hand", to="o.txt")
    # what is no table
    assert Use(p, "pages", "junk.bin")("source")["kind"] == "" if open(at("junk.bin"), "wb").write(bytes(range(256)) * 9) else True
    # a file in a cell
    run("sql", at("d.vcol"), "CREATE TABLE files (id INT, f BYTEA, g VCOL)")
    run("sql", at("d.vcol"), "INSERT INTO files VALUES (1, NULL, NULL), (2, NULL, NULL)")
    cell = dict(table="files", column="f", row=1)
    refused(db, "cell", **cell)
    db("cell_put", to="hand.vcol", **cell)
    i = db("cell", **cell)
    assert i["kind"] == "dataset" and i["level"] == 2 and [(t["name"], t["rows"]) for t in i["tables"]] == [("hand", 2), ("none", 0)] and i["bytes"] == os.path.getsize(at("hand.vcol")), i
    assert db("cell_rows", inner="hand", start=1, count=9, **cell)["rows"] == rows(q, "hand")[1:]
    db("cell_out", to="taken.vcol", **cell)
    assert open(at("taken.vcol"), "rb").read() == open(at("hand.vcol"), "rb").read()
    whole = dict(table="files", column="g", row=0)
    db("cell_put", to="hand.vcol", **whole)
    assert db("cell", **whole) == i
    refused(db, "cell_put", to="s.csv", **whole)
    refused(db, "cell_put", to="s.csv", table="files", column="id", row=0)
    db("cell_put", to="s.csv", **cell)
    assert db("cell", **cell)["kind"] == ""
    s.end()
    left = [n for r, _, l in os.walk(d) for n in l if n.endswith((".wal", ".lock")) or "tmp" in n or ".take-" in n]
    assert not left, left


def doubts(d):                           # what may be wrong in a table, and mending it
    s, p, at = begin(d)
    run = lambda *a: subprocess.run([VCOL, *a], check=True, capture_output=True, text=True).stdout
    rows = lambda u, t, **k: u("rows", table=t, count=1000, **k)["rows"]
    city = ["Rome", "rome", "Rome", "ROME", "Lyon", "Bern"]
    data = [[k, city[k % 6], "%d" % (k * 3), "2026-01-%02d" % (k % 28 + 1), " a  b" if k == 7 else "a b", "0%d" % k, 1e6 if k == 9 else k % 10, "1026-05-05" if k == 3 else "2026-05-05", "x" if k == 5 else "%d.5" % k, None if k % 2 else k] for k in range(60)]
    data.append([4, "lyon", *data[4][2:]])
    cols = [{"name": n, "type": t} for n, t in zip(["id", "city", "num", "day", "note", "code", "far", "when", "most", "half"], ["number", "text", "text", "text", "text", "text", "number", "date", "text", "number"])]
    run("init", at("d.vcol"))
    for name in ("one.vcol", "d.vcol"):
        q, b = Use(p, "pages", name), Use(p, "blocks", name)
        q("table_new", table="t one", columns=cols, data=json.dumps(data).encode())
        r = q("check_table", table="t one")
        f = {x["id"]: x for x in r["findings"]}
        assert r["rows"] == 61 and r["columns"] == 10 and sorted(f) == sorted(["twice:", "case:city", "number:num", "date:day", "spaces:note", "far:far", "time:when", "notnumber:most", "empty:half"]), sorted(f)
        assert {k: x["rows"] for k, x in f.items()} == {"twice:": 1, "case:city": 21, "number:num": 61, "date:day": 61, "spaces:note": 1, "far:far": 1, "time:when": 1, "notnumber:most": 1, "empty:half": 30}, f
        assert r["fine"] == [], r["fine"]
        for k, x in f.items():                       # the condition shows these rows; a copy comes with the row that it is a copy of
            n = b("run", table="t one", steps=[{"do": "filter", "where": x["where"]}], count=0, total=True)["total"]
            assert n == x["rows"] + (k == "twice:"), (k, n, x)
            if "fix" in x: b("run", table="t one", steps=x["fix"]["steps"], count=1)
        assert f["spaces:note"]["now"] == [[" a  b", "a b"]] and sorted(f["case:city"]["now"]) == [["ROME", "Rome"], ["lyon", "Lyon"], ["rome", "Rome"]] and f["notnumber:most"]["where"]["values"] == ["x"], f
        for bad in ("empty:half", "far:far", "notnumber:most", "case:", "x", "number:most"): refused(q, "mend", table="t one", id=bad)
        refused(q, "mend", table="t one", id="case:city", also=True)
        assert rows(q, "t one") == data
        want = [list(x) for x in data]
        for x in want: x[1], x[2], x[4] = {"rome": "Rome", "ROME": "Rome", "lyon": "Lyon"}.get(x[1], x[1]), int(x[2]), "a b"
        assert [q("mend", table="t one", id=k)["rows"] for k in ("case:city", "spaces:note", "number:num", "date:day")] == [21, 1, 61, 61]
        assert rows(q, "t one") == want, [x for x in zip(rows(q, "t one"), want) if x[0] != x[1]][:3]
        assert [c["type"] for c in q("facts")["tables"][0]["columns"]][2:4] == ["number", "date"]
        assert q("mend", table="t one", id="twice:")["rows"] == 1 and rows(q, "t one") == want[:60]
        r = q("check_table", table="t one")
        assert [x["id"] for x in r["findings"]] == ["far:far", "time:when", "notnumber:most", "empty:half"] and "No row is there twice" in r["fine"] and "No text is written in several ways" in r["fine"], r
        q("table_new", table="none", columns=cols, data=b"[]")
        assert q("check_table", table="none") == {"rows": 0, "columns": 10, "findings": [], "fine": []}
    s.end()


def pages_of(d):                         # a smaller file with only what some pages need, and pages that were made for another file
    s, p, at = begin(d)
    run = lambda *a: subprocess.run([VCOL, *a], check=True, capture_output=True, text=True).stdout
    q = Use(p, "pages", "tea.vcol")
    run("init", at("tea.vcol"))
    shops = [[1, "Rome", "2001-02-03", "x"], [2, "Lyon", "2005-06-07", "y"], [3, "Bern", "2010-11-12", "z"]]
    sales = [[k, "2025-%02d-%02d" % (k % 12 + 1, k % 5 + 1), k % 3 + 1 if k % 50 else None, "tea %d" % (k % 4), 1 + k % 7 / 4, k % 9 if k % 11 else None, "secret %d" % k] for k in range(600)]
    typed = lambda *l: [{"name": n, "type": t} for n, t in l]
    sc, tc = typed(("shop", "number"), ("city", "text"), ("opened", "date"), ("memo", "text")), typed(("id", "number"), ("day", "date"), ("shop", "number"), ("item", "text"), ("price", "number"), ("amount", "number"), ("note", "text"))
    q("table_new", table="shops", columns=sc, data=json.dumps(shops).encode())
    q("table_new", table="sales", columns=tc, data=json.dumps(sales).encode())
    q("table_new", table="staff", columns=typed(("name", "text")), data=b'[["Ann"]]')
    lists = lambda c: [[x["name"], x["type"]] for x in c]
    look = {"do": "lookup", "table": "shops", "on": "shop", "take": ["city"]}
    objs = [("table", "sales", {"key": ["id"], "columns": lists(tc), "look": {"price": {"places": 2}, "note": {"unit": "x"}}}), ("table", "shops", {"key": ["shop"], "columns": lists(sc), "label": "=[city]"}),
            ("link", "shop of the sale", {"from": ["sales", "shop"], "to": ["shops", "shop"]}),
            ("summary", "revenue", {"title": "Revenue", "table": "sales", "formula": "=SUM([price]*[amount])"}), ("input", "raise", {"value": 0.5}),
            ("sheet", "Best items", {"table": "sales", "steps": [{"do": "group", "by": ["item"], "values": [{"summary": 4}, {"column": "amount", "do": "average"}, {"do": "count"}]}, {"do": "sort", "by": ["-revenue"]}]}),
            ("summary", "margin", {"table": "sales", "formula": "revenue * (1 + raise) / SUM([amount])"}), ("sheet", "All", {"table": "sales", "steps": [{"do": "hide", "columns": ["price"]}]}),
            ("summary", "middle", {"table": "sales", "formula": "=MEDIAN([price])"}), ("summary", "many", {"table": "sales", "formula": "=AVERAGE([price]) + MAX([amount]) - MIN(price) + COUNT([amount])"}),
            ("page", "Overview", {"choices": [{"id": 1, "kind": "list", "column": ["shops", "city"]}, {"id": 9, "kind": "period", "column": ["sales", "day"]}], "inputs": [5], "rows": [
                [{"id": 2, "width": 4, "kind": "number", "summary": 4, "compare": "before", "line": "month", "date": "day"}, {"id": 12, "width": 4, "kind": "number", "summary": 10}, {"id": 13, "width": 4, "kind": "number", "title": "Middle", "summary": 9}],
                [{"id": 3, "width": 8, "kind": "chart", "table": "sales", "steps": [look], "chart": {"kind": "line", "x": {"column": "day", "unit": "month"}, "series": "city", "y": {"summary": 4}}}, {"id": 4, "width": 4, "kind": "sheet", "sheet": 6, "count": 10}],
                [{"id": 6, "width": 6, "kind": "cross", "table": "sales", "down": ["item"], "across": [{"column": "day", "unit": "quarter"}], "values": [{"summary": 7}, {"column": "amount", "do": "max"}], "totals": True}, {"id": 7, "width": 6, "kind": "calculation", "lines": [{"name": "a", "summary": 4}, {"name": "b", "formula": "a * (1 + raise)"}]}],
                [{"id": 14, "width": 12, "kind": "sheet", "sheet": 8}], [{"id": 5, "width": 12, "kind": "text", "text": "We earned {revenue}.", "without": [1]}]]}),
            ("dataset", "dataset", {"title": "Tea", "first": 11, "pages": [11], "colours": {"shops.city": {"Rome": 1}, "staff.name": {"Ann": 1}}})]
    q("save", revision=0, objects=[{"number": 0, "kind": k, "name": n, "text": t} for k, n, t in objs])
    ids = [2, 12, 3, 4, 6, 7, 5]
    picks = [{}, {"1": ["Rome"]}, {"1": ["Lyon", None], "9": {"from": "2025-02-01", "to": "2025-04-30"}}]
    def same(a, b):                       # numbers worked out in another order
        if isinstance(a, float) or isinstance(b, float): return a is not None and b is not None and math.isclose(a, b, rel_tol=1e-9, abs_tol=1e-9)
        if isinstance(a, list): return isinstance(b, list) and len(a) == len(b) and all(map(same, a, b))
        if isinstance(a, dict): return isinstance(b, dict) and a.keys() == b.keys() and all(same(a[k], b[k]) for k in a)
        return a == b
    ask = lambda u, i, c: u("run", page=11, block=i, choices=c, inputs={"raise": 0.25})["answer"]
    for how in ("sums", "rows"):
        dry = q("part", objects=[11], how=how, dry=True)
        goes = {(c["table"], c["name"]): c["goes"] for c in dry["columns"]}
        assert dry["of"] == 604 and goes["staff", "name"] == "no" and goes["shops", "city"] == goes["shops", "shop"] == "yes" and goes["shops", "memo"] == "no", dry
        assert goes["sales", "price"] == ("sums" if how == "sums" else "yes") and goes["sales", "note"] == ("no" if how == "sums" else "yes") and all(c["why"] for c in dry["columns"]), goes
        assert [x["block"] for x in dry["left_out"]] == (["Middle", "sheet"] if how == "sums" else []) and all(x["why"] and x["page"] == 11 for x in dry["left_out"]), dry["left_out"]
        name = how + ".vcol"
        refused(q, "part", objects=[11], how=how, to="tea.vcol")
        r = q("part", objects=[11], how=how, to=name)
        assert r == dry
        n = Use(p, "pages", name)
        f = {t["name"]: t for t in n("facts")["tables"]}
        assert sorted(f) == ["sales", "shops"] and sum(t["rows"] for t in f.values()) == r["rows"] and (how == "rows") == (f["sales"]["rows"] == 600), f
        raw = open(at(name), "rb").read()
        assert (b"secret 5" in raw) <= (how == "rows") and [c["name"] for c in f["shops"]["columns"]] == ["shop", "city"]
        l = n("list", check=True)
        assert not l["missing"] and not l["problems"], l
        for c in picks:
            for i in ids + [13, 14][: 0 if how == "sums" else 2]: assert same(ask(q, i, c), ask(n, i, c)), (how, i, c, ask(q, i, c), ask(n, i, c))
        if how == "sums": assert [b["id"] for x in n("get", number=11)["text"]["rows"] for b in x] == ids
        refused(q, "part", objects=[11], how=how, to=name)
        refused(q, "part", objects=[11], how=how, to=name, replace=True)      # a Vcol file never makes room for another
        n = Use(p, "pages", "one " + name)
        assert q("part", objects=[6], how=how, to="one " + name)["left_out"] == [] and [t["name"] for t in n("facts")["tables"]] == ["sales"]
        assert same(n("run", sheet=6), {**q("run", sheet=6), "revision": n("list")["revision"]}), (n("run", sheet=6), q("run", sheet=6))
    refused(q, "part", objects=[4], how="rows", dry=True)
    refused(q, "part", objects=[8], how="sums", to="no.vcol")
    assert q("part", objects=[8], how="sums", dry=True)["left_out"][0]["page"] == 8 and not os.path.exists(at("no.vcol"))
    # the same pages beside another database: its names differ
    o = Use(p, "pages", "other.vcol")
    run("init", at("other.vcol"))
    sc[1]["name"], tc[5]["name"] = "town", "pieces"
    o("table_new", table="shops", columns=sc, data=json.dumps(shops).encode())
    o("table_new", table="sold", columns=tc, data=json.dumps(sales).encode())
    Use(p, "config", "tea.vcol")("out", name="tea.dvcol", to="other.dvcol")
    assert o("list")["other_file"]
    before = o("list")
    r = o("foreign")
    needs = {(x["table"], x.get("column")): (x["found"], x["how"]) for x in r["needs"]}
    assert needs["shops", None] == ("shops", "same") and needs["shops", "city"] == ("town", "place") and needs["shops", "shop"] == ("shop", "same") and needs["sales", None] == ("", ""), needs
    assert [(x["name"], x["fit"]) for x in r["objects"]][-1] == ("Overview", 0), r["objects"]
    run("sql", at("other.vcol"), "ALTER TABLE sold RENAME COLUMN pieces TO amount")
    r = o("foreign")
    needs = {(x["table"], x.get("column")): (x["found"], x["how"]) for x in r["needs"]}
    assert needs["sales", None] == ("sold", "place") and needs["sales", "amount"] == ("amount", "same") and [(x["name"], x["blocks"], x["fit"]) for x in r["objects"]] == [("Best items", 1, 1), ("All", 1, 1), ("Overview", 9, 9)], r
    refused(o, "save", revision=before["revision"], objects=[])
    answers = [{k: v for k, v in (("table", x["table"]), ("column", x.get("column")), ("to", x["found"])) if v is not None} for x in r["needs"]]
    refused(o, "adopt", answers=[{"table": "sales", "to": "nowhere"}])
    refused(o, "adopt", answers=[{"table": "shops", "column": "shop", "to": "town"}])
    assert o("list") == before
    o("adopt", answers=answers)
    l = o("list", check=True)
    assert not l.get("other_file") and not l["missing"] and not l["problems"], l
    for i in ids: assert same(ask(q, i, {}), ask(o, i, {})), (i, ask(q, i, {}), ask(o, i, {}))
    name = o("disown")["name"]
    assert name == "other.dvcol.old" and os.path.getsize(at(name)) > 1000 and o("list")["objects"] == []
    refused(o, "disown")
    s.end()
    left = [n for r, _, l in os.walk(d) for n in l if n.endswith((".wal", ".lock")) or "tmp" in n]
    assert not left, left


def beside(d):                           # what lies in Config.vcol, packages, and what may be done with a file
    os.mkdir(os.path.join(d, "own"), 0o700)
    s, p, at = begin(d, data=os.path.join(d, "own"))
    e = Use(p, "places", "")("example")
    Use(p, "places", e["path"], folder=e["folder"])("fetch", to="example.vcol")
    c = Use(p, "config", "example.vcol")
    l = c("list")
    assert [f["name"] for f in l["files"]] == ["example.dvcol"] and at("") not in json.dumps(l), l
    assert c("check") == {"files": [{"name": "example.dvcol", "ok": True}], "wrong": 0}
    c("out", name="example.dvcol", to="copy.dvcol")
    assert os.path.getsize(at("copy.dvcol")) == l["files"][0]["bytes"]
    refused(c, "out", name="example.dvcol", to="copy.dvcol")
    refused(c, "out", name="none.dvcol", to="copy2.dvcol")
    was = c("aside", name="example.dvcol")["name"]
    assert "-aside-" in was and [f["name"] for f in c("list")["files"]] == [was]
    assert Use(p, "places", "example.vcol")("what")["pages"] == 0
    assert c("move", name=was, of="example.vcol") == {"name": "example.dvcol"}
    assert Use(p, "places", "example.vcol")("what")["pages"] == 1
    for bad in {"name": "../x.dvcol"}, {"name": "example.dvcol", "of": "../b.vcol"}, {"name": "example.vcol", "of": "b.vcol"}:
        refused(c, "move", **bad)
    assert c("list")["beside"] == ["copy.dvcol"]
    assert c("tidy")["after"] <= c("tidy")["before"]
    k = Use(p, "package", "example.vcol")
    r = k("pack", to="gift.pkg.vcol")
    assert r["files"] >= 1 and os.path.exists(at("gift.pkg.vcol")) and at("") not in json.dumps(r), r
    g = Use(p, "package", "gift.pkg.vcol")
    assert "example.vcol" in [f["name"] for f in g("list")["files"]] and g("check")["wrong"] == 0
    g("unpack", to="unpacked")
    assert Use(p, "places", "unpacked/example.vcol")("what")["pages"] == 1
    refused(g, "unpack", to="../out")
    refused(k, "pack", to="gift.pkg.vcol")
    m = Use(p, "perms", "example.vcol")
    m("set", as_="readonly")
    assert run_(["sql", at("example.vcol"), "INSERT INTO shops VALUES (9, 'x', NULL)"]).returncode != 0
    assert at("") not in json.dumps(m("get"))
    m("set", as_="all")
    assert run_(["sql", at("example.vcol"), "INSERT INTO shops VALUES (9, 'x', NULL)"]).returncode == 0
    s.end()


def run_(a):
    return subprocess.run([VCOL, *a], capture_output=True, text=True, timeout=60)


def users(d):                            # with a file of users: nobody gets by way of these questions what the permissions keep from them
    data, files, master, _ = with_users(d, ("boss", "all, grant, users"), ("one", 'select on "FILES/a.vcol"; all on "FILES/own/*"'), ("part", 'select on "FILES/b.vcol#main.t"'))
    s = Service(files, more=("--master-file", master), data=data)
    boss = Page(s)
    login(boss, "boss")
    os.makedirs(files + "/own")
    for n in "a", "b":
        assert run_(["init", "%s/%s.vcol" % (files, n)]).returncode == 0
        assert run_(["sql", "%s/%s.vcol" % (files, n), "CREATE TABLE t (id INT PRIMARY KEY, x TEXT); INSERT INTO t VALUES (1, 'zebra'); CREATE TABLE hidden (y TEXT); INSERT INTO hidden VALUES ('zebra')"]).returncode == 0
    shutil.copytree(files + "/own", files + "/closed")
    put(files + "/closed/x.txt", b"zebra")
    put(files + "/own/mine.txt", b"zebra")
    hub = Use(boss, "places", "")
    assert {f["path"] for f in hub("files")["files"]} == {"a.vcol", "b.vcol", "own/mine.txt", "closed/x.txt"}, hub("files")
    hub("keep", text='{"of":"boss"}')
    q = Page(s, secret=boss.secret)
    login(q, "one")
    mine = Use(q, "places", "")
    seen = {f["path"]: f for f in mine("files")["files"]}
    assert set(seen) == {"a.vcol", "own/mine.txt"} and seen["a.vcol"]["tables"] == 2, seen
    assert mine("kept") is None and hub("kept") == {"of": "boss"}
    assert {h["at"]["path"] for h in mine("find", text="zebra")["hits"]} == {"a.vcol"}
    c = mine("check")
    assert c["files"] == 2, c
    assert mine("people")["files"] == []
    a = Use(q, "places", "a.vcol")
    assert a("about")["rights"][0]["may"] == "read"
    for of, path, do, k in [("places", "b.vcol", "what", {}), ("places", "b.vcol", "about", {}), ("places", "", "example", {}), ("places", "", "hold", {"files": [{"folder": 0, "path": "a.vcol"}]}), ("places", "a.vcol", "fetch", {"to": "b2.vcol"}),
                            ("file", "closed/x.txt", "read", {}), ("file", "a.vcol", "write", {"data": b"x"}), ("pages", "b.vcol", "list", {}), ("pages", "a.vcol", "save", {"revision": 0, "objects": [{"number": 0, "kind": "page", "name": "p", "text": {"rows": []}}]}),
                            ("versions", "a.vcol", "init", {"note": "x"}), ("perms", "a.vcol", "set", {"set": "all"}), ("package", "b.vcol", "pack", {"to": "own/b.pkg.vcol"}), ("config", "b.vcol", "list", {}), ("archive", "closed/x.txt", "list", {})]:
        refused(Use(q, of, path), do, **k)
    assert mine("tidy") == {"bytes": 0}
    a("fetch", to="own/copy.vcol")                                     # a file that may be read whole may be copied to where may be written
    assert Use(q, "places", "own/copy.vcol")("what")["rows"] == 2
    e = fails(-4, lambda: q.wait(q.send(37, (1, 1), (2, 1), (3, 80), (4, 24), (5, 0))))
    r = Page(s, secret=boss.secret)
    login(r, "part")
    seen = Use(r, "places", "")("files")["files"]
    assert [sorted(f) for f in seen] == [sorted(["folder", "path", "what", "size", "mtime", "versions", "changed"])] and seen[0]["path"] == "b.vcol", seen
    assert Use(r, "places", "")("find", text="zebra")["hits"] == []
    # what a page brings is for that page alone, and opens nothing else
    k = Use(r, "drop")("begin", name="mine.csv", size=6)
    t = Use(r, "drop", k["path"], 900)
    t("part", at=0, data=b"a\nzeb\n")
    t("end")
    assert Use(r, "file", k["path"], 900)("read", bytes_=True) == b"a\nzeb\n"
    for w in (q,):                                                     # boss may do all with every file
        refused(Use(w, "file", k["path"], 900), "read", bytes_=True)
    for w in (Use(r, "places", "", 900), Use(r, "places", k["path"], 900)):
        assert [f["path"] for f in w("files")["files"]] == ["b.vcol"] and w("find", text="zebra")["hits"] == []
    refused(t, "keep", to="own/taken.csv")
    refused(Use(r, "file", "own/mine.txt"), "read", bytes_=True)
    r.ask(33, (1, 1), (2, 1), (3, 900), (4, k["path"]))
    k = Use(q, "drop")("begin", name="b.txt", size=1)
    t = Use(q, "drop", k["path"], 900)
    t("part", at=0, data=b"b")
    t("end")
    t("keep", to="own/taken.txt")
    refused(t, "keep", to="closed/taken.txt")
    Use(q, "seal", "own/k.key")("keygen", to="own/k.pub")
    Use(q, "archive", "own/z.vcol")("pack", to="own")                  # a right on something in a folder is none on the whole of it
    Use(q, "archive", "own/z.vcol")("unpack", to="own/again")
    Use(q, "file", "own/new/deep/x.txt")("write", data=b"x", folders=True)
    assert {x["path"] for x in Use(q, "file", "")("below")} >= {"a.vcol", "own/mine.txt"} and not [x for x in Use(q, "file", "")("below") if x["path"].startswith(("b.vcol", "closed"))]
    Use(q, "package", "own/copy.vcol")("pack", to="own/p.pkg.vcol")
    for of, path, do, k in [("seal", "a.vcol", "seal", {"key": {"path": "own/k.key"}}), ("seal", "b.vcol", "info", {}), ("seal", "closed/k.key", "keygen", {"to": "own/z.pub"}), ("about", "b.vcol", "schema", {}), ("about", "a.vcol", "compare", {"to": "b.vcol"}),
                            ("about", "a.vcol", "split", {"to": "closed/p", "rows": 1}), ("folder", "", "files", {}), ("folder", "closed", "list", {}), ("many", "", "count", {}), ("age", "", "tidy", {"rules": []}), ("set", "closed/x.ptn.lku", "create", {}),
                            ("copies", "a.vcol", "promote", {}), ("addons", "", "list", {}), ("seal", "a.vcol", "forget", {}), ("archive", "own/all.vcol", "pack", {"to": ""}),
                            ("package", "", "pack", {"to": "own/all.pkg.vcol"}), ("archive", "own/z.vcol", "unpack", {"to": ""}), ("package", "own/p.pkg.vcol", "unpack", {"to": ""})]:
        try:
            r = Use(q, of, path)(do, **k)
        except Fail as e:
            assert e.code == -4, (of, do, str(e))
        else:
            raise AssertionError("%s %s %s: it went through: %s" % (of, path, do, r))
    s.end()


def told(d):                             # what is said about the files of a file system: only about those that somebody sees in there
    data, files, master, _ = with_users(d, ("boss", "all, grant, users"), ("one", "all"))
    s = Service(files, more=("--master-file", master), data=data)
    boss = Page(s)
    login(boss, "boss")
    one = Page(s, secret=boss.secret)
    login(one, "one")
    f = Use(boss, "fs", "fs.vcol")
    f("make", mode="mask16", first="boss", keep=0)
    o = Use(one, "fs", "fs.vcol")                                      # nobody in there yet, with every right on the file: the administrator, who sees all
    o("user_add", name="one", kind="user", signin=[u["signin"] for u in o("facts")["users"] if u["name"] == "boss"][0] + 1)
    all_, look, none = 0xFFFF, 0x1111, 0
    perm = lambda path, o: f("perm", path=path, mode="mask16", perm=all_ << 32 | o)
    perm("/", look)
    for p, o in ("/open", look), ("/shut", none), ("/blind", 0x0010):                 # blind: it may be entered, and nobody sees that it is there
        f("folder", path=p)
        for n, r in ("seen", look), ("mine", look | 0x0200), ("dark", none):
            f("write", path=p + "/" + n, data=b"x")
            perm(p + "/" + n, r)
        perm(p, o)
    n = {x["path"]: x["id"] for x in f("walk", path="/")}
    b = Use(boss, "descriptions", "fs.vcol")
    obj = [{"kind": "path", "name": str(i), "text": {"title": "T " + p, "path": p, "later": 1}} for p, i in sorted(n.items())]
    obj += [{"kind": "view", "name": p, "text": {"as": "list"}} for p in ("/", "/open", "/shut")]
    obj += [{"kind": "search", "name": p, "text": {"for": "x", **({"below": p} if p != "all" else {})}} for p in ("all", "/open", "/shut")]
    r = b("save", revision=0, objects=obj)
    no = {(o["kind"], o["name"]): k for o, k in zip(obj, r["numbers"])}
    l = b("list", texts=True)
    assert l["filtered"] is True and len(l["objects"]) == len(obj), l
    q = Use(one, "descriptions", "fs.vcol")
    assert Use(one, "fs", "fs.vcol")("facts")["user"]["name"] == "one"
    l = q("list", texts=True, check=True)
    assert {(o["kind"], o["text"].get("path", o["name"])) for o in l["objects"]} == {("path", "/open"), ("path", "/open/seen"), ("path", "/open/mine"), ("view", "/"), ("view", "/open"), ("search", "all"), ("search", "/open")}, l
    assert l["missing"] == [] and l["filtered"] is True and "shut" not in str(l) and "dark" not in str(l) and "blind" not in str(l), l
    assert len(q("list", kind="path")["objects"]) == 3 and "text" not in q("list")["objects"][0]
    hid, mine, seen = (no["path", str(n[p])] for p in ("/shut/seen", "/open/mine", "/open/seen"))
    fails(-2, lambda: q("get", number=hid))
    assert q("get", number=mine)["text"] == {"title": "T /open/mine", "path": "/open/mine", "later": 1}
    for k in (dict(objects=[{"number": hid, "text": {"title": "x"}}]), dict(objects=[{"number": seen, "text": {"title": "x"}}]), dict(objects=[{"kind": "path", "name": str(n["/shut/dark"]), "text": {}}]),
              dict(objects=[{"kind": "path", "name": "99999", "text": {"path": "/open/seen"}}]), dict(objects=[{"number": mine, "name": str(n["/open/dark"])}]), dict(objects=[{"kind": "view", "name": "/blind", "text": {}}])):
        fails(-4, lambda: q("save", revision=1, **k))
    fails(-4, lambda: q("drop", revision=1, numbers=[mine, hid]))
    fails(-4, lambda: Use(one, "config", "fs.vcol")("out", name="fs.fvcol", to="x.bin"))
    assert q("save", revision=1, objects=[{"number": mine, "text": {"title": "New"}}])["revision"] == 2
    # moved by somebody: the place that was written down is an old one, and where it came from is told to nobody
    f("move", path="/shut/seen", as_="/open/came")
    t = q("get", number=hid)["text"]
    assert t["title"] == "T /shut/seen" and t["path"] == "/open/came", t
    assert b("list", check=True)["missing"] == []
    s.end()


def drives(d):                           # in a browser: the folders of the service, never the drives of the computer
    s = Service(d)
    p = Page(s)
    os.makedirs(os.path.join(d, "in"))
    for n, b in (("a.txt", b"five5"), (".hidden", b"h"), ("in/b.txt", b"123")):
        open(os.path.join(d, n), "wb").write(b)
    os.symlink("/etc", os.path.join(d, "out"))
    q = Use(p, "pc", "")
    o = q("drives")
    assert o["whole"] is False and [x["no"] for x in o["places"]] == [0] and o["places"][0]["kind"] == "folder" and "list" in o["can"], o
    l = q("list", hidden=True)["entries"]
    assert [x["name"] for x in l][:2] == ["in", "a.txt"] and not {".hidden", "out"} & {x["name"] for x in l}, l
    assert Use(p, "pc", "a.txt")("info")["size"] == 5 and Use(p, "pc", "in")("size")["bytes"] == 3
    for f in 901, 910, 950, 999:
        for of, ask in ("pc", {"do": "list"}), ("pc", {"do": "info"}), ("pc", {"do": "size"}), ("pc", {"do": "plan", "names": ["passwd"]}), ("pc", {"do": "copy", "names": ["passwd"]}), ("file", {"do": "facts"}), ("file", {"do": "below"}):
            try:
                r = Use(p, of, "etc" if of == "file" else "", folder=f)(**ask)
            except Exception as e:
                assert "123" not in str(e)
            else:
                raise AssertionError((f, of, ask, r))
    for ask in {}, {"change": True}:
        try:
            q("may", **ask)
        except Exception as e:
            assert "window" in str(e), e
        else:
            raise AssertionError("may")
    for path in "..", "out", "out/passwd", ".hidden", "/etc":
        try:
            r = Use(p, "pc", path)("list")
        except Exception:
            continue
        raise AssertionError((path, r))


def tenants(d):                          # descriptions for people of a tenant: their folder is "/" for them
    data, files, master, _ = with_users(d, ("boss", "all, grant, users"), ("ada", "all"), ("bea", "all"), ("adm", "all"))
    s = Service(files, more=("--master-file", master), data=data)
    boss = Page(s)
    login(boss, "boss")
    pages = {}
    for n in "ada", "bea", "adm":
        pages[n] = Page(s, secret=boss.secret)
        login(pages[n], n)
    Use(boss, "fs", "fs.vcol")("make", mode="mask16", first="boss", keep=0)
    o = Use(pages["adm"], "fs", "fs.vcol")                             # nobody in there, with every right on the file: the administrator
    first = [u["signin"] for u in o("facts")["users"] if u["name"] == "boss"][0]
    for k, (n, t) in enumerate((("ada", "red"), ("bea", "blue")), 1):
        o("owner", path="/" + t, owner=o("user_add", name=n, kind="user", signin=first + k, tenant=o("tenant_add", name=t)["id"])["id"])
    seen = {}
    for n in "ada", "bea":                                             # both have a folder and a file with the same names
        f = Use(pages[n], "fs", "fs.vcol")
        assert f("facts")["user"]["name"] == n
        f("folder", path="/plans")
        f("write", path="/plans/a.txt", data=n.encode())
        seen[n] = {x["path"]: x["id"] for x in f("walk", path="/")}
        assert set(seen[n]) == {"/plans", "/plans/a.txt"}, seen
    q = {n: Use(pages[n], "descriptions", "fs.vcol") for n in pages}
    rev = 0
    for n in "ada", "bea":
        rev = q[n]("save", revision=rev, objects=[{"kind": "path", "name": str(i), "text": {"title": "%s of %s" % (p, n), "path": p}} for p, i in seen[n].items()])["revision"]
    rev = q["adm"]("save", revision=rev, objects=[{"kind": "files", "text": {"title": "All tenants"}}, {"kind": "view", "name": "/", "text": {"as": "list"}}, {"kind": "view", "name": "/plans", "text": {"as": "list"}},
                                                  {"kind": "search", "name": "secret plan of blue", "text": {"for": "x"}}])["revision"]
    whole = q["adm"]("list", texts=True, check=True)
    assert len(whole["objects"]) == 8 and [m["name"] for m in whole["missing"]] == ["/plans"], whole      # at the top there is no folder that is called so
    for n, other in ("ada", "bea"), ("bea", "ada"):
        l = q[n]("list", texts=True, check=True)
        assert {(o["kind"], o["text"]["path"], o["text"]["title"]) for o in l["objects"]} == {("path", p, "%s of %s" % (p, n)) for p in seen[n]}, l
        assert l["missing"] == [] and l["filtered"] is True and other not in str(l["objects"]) and "blue" not in str(l["objects"]) and "red" not in str(l["objects"]), l
        theirs = [o["number"] for o in whole["objects"] if o["kind"] == "path" and int(o["name"]) in seen[other].values()][0]
        mine = l["objects"][0]["number"]
        fails(-2, lambda: q[n]("get", number=theirs))
        for k in ({"number": theirs, "text": {"title": "x"}}, {"kind": "path", "name": str(seen[other]["/plans"]), "text": {"path": "/plans"}}, {"kind": "files", "text": {"title": "x"}}, {"kind": "view", "name": "/plans", "text": {}},
                  {"kind": "search", "name": "s", "text": {"for": "x"}}, {"kind": "mount", "name": "m", "text": {}}, {"number": mine, "name": str(seen[other]["/plans"])}):
            fails(-4, lambda: q[n]("save", revision=rev, objects=[k]))
        fails(-4, lambda: q[n]("drop", revision=rev, numbers=[theirs]))
    # moved by themselves: it goes along, and the other one notices nothing
    Use(pages["ada"], "fs", "fs.vcol")("move", path="/plans/a.txt", as_="/b.txt")
    t = {o["text"]["path"] for o in q["ada"]("list", texts=True)["objects"]}
    assert t == {"/plans", "/b.txt"}, t
    assert len(q["adm"]("list", check=True)["missing"]) == 1
    s.end()


def places(d):                           # what the hub asks: all files together
    os.mkdir(os.path.join(d, "own"), 0o700)
    s, p, at = begin(d, data=os.path.join(d, "own"))      # what the hub keeps does not go among the settings of whoever runs this
    run = lambda *a: subprocess.run([VCOL, *a], check=True, capture_output=True, text=True).stdout
    q = Use(p, "places", "")
    ask = lambda path, do, **k: Use(p, "places", path)(do, **k)
    assert q("files")["files"] == [] and q("kept") is None and q("checked") is None
    q("keep", text=json.dumps({"settings": {"days": 7}}))
    assert q("kept") == {"settings": {"days": 7}}
    refused(q, "keep", text="[1]")
    ex = q("example")
    assert ex == {"folder": 899, "path": "example.vcol"} == q("example") and not os.path.exists(at("example.vcol"))      # never among the files of the person
    assert Use(p, "places", "example.vcol", folder=899)("what")["tables"] == 2
    Use(p, "places", "example.vcol", folder=899)("fetch", to="example.vcol")
    k = ask("example.vcol", "what")
    assert (k["what"], k["tables"], k["rows"], k["pages"], k["versions"], k["changed"]) == ("database", 2, 484, 1, 0, None), k
    os.makedirs(at("trip"))
    for n in range(6): put(at("trip", "note %d.txt" % n), b"line one\nthe zebra %d is here\n" % n)
    put(at("trip", "boat.bin"), os.urandom(400000))
    put(at("in.csv"), b"a,b\n1,2\n")
    run("archive", at("trip.vcol"), "pack", at("trip"))
    run("ver", at("trip.vcol"), "init", "-m", "the first trip")
    run("archive", at("trip.vcol"), "put", at("in.csv"), "in.csv")
    os.makedirs(at("copy"))
    shutil.copy(at("trip.vcol"), at("copy", "trip.vcol"))
    shutil.copy(at("in.csv"), at("copy", "other.csv"))
    f = Use(p, "fs", "office.vcol")
    f("make", mode="mask16", first="anna", keep=0)
    f("folder", path="/Contracts")
    f("write", path="/Contracts/lease.txt", data=b"the zebra begins in May")
    f("user_add", name="bob")
    all_ = {x["path"]: x for x in q("files")["files"]}
    assert set(all_) == {"example.vcol", "trip.vcol", "in.csv", "copy/trip.vcol", "copy/other.csv", "office.vcol"} | {"trip/note %d.txt" % n for n in range(6)} | {"trip/boat.bin"}, sorted(all_)
    t = all_["trip.vcol"]
    assert t["what"] == "archive" and t["files"] == 8 and t["versions"] == 1 and t["changed"] == {"files": 1} and t["older"] > 0, t
    assert all_["office.vcol"]["what"] == "fs" and all_["office.vcol"]["files"] == 1 and all_["office.vcol"]["people"] == 2, all_["office.vcol"]
    assert all_["in.csv"]["what"] == "import" and all_["trip/note 1.txt"]["what"] == "other"
    a = ask("trip.vcol", "about")
    assert a["file"] == t and a["newest"]["note"] == "the first trip" and a["checked"] is None and a["rights"][0]["may"] == "all" and {(c["path"], c["same"]) for c in a["copies"]} == {("copy/trip.vcol", True)}, a
    a = ask("in.csv", "also")
    assert {(c["path"], c["where"], c["same"]) for c in a} == {("trip.vcol", "in it: in.csv", True), ("copy/trip.vcol", "in it: in.csv", True), ("copy/other.csv", "copy", True)}, a
    h = q("find", text="ZEBRA", most=100)
    assert h["all"] == {"archive": 12, "explorer": 1} and len(h["hits"]) == 13 and {x["inside"] for x in h["hits"] if x["use"] == "explorer"} == {"/Contracts/lease.txt"}, h
    assert {x.get("inside") for x in h["hits"] if x["at"]["path"] == "trip.vcol"} == {"note %d.txt" % n for n in range(6)}, h
    h = q("find", text="lyon")
    assert [(x["name"], x["table"], x["use"]) for x in h["hits"]] == [("shops", "shops", "database")] and "row 2" in h["hits"][0]["note"], h
    names = lambda w: {(x["use"], x["name"]) for x in q("find", text=w, most=100)["hits"]}
    assert ("dataset", "Overview") in names("overv") and ("explorer", "bob") in names("bob") and ("versions", "the first trip") in names("first trip") and ("database", "sales") in names("sales")
    assert len(q("find", text="zebra", most=2)["hits"]) == 2
    c = q("check")
    lines = {x["what"]: x for x in c["lines"]}
    assert c["files"] == 13 and c["damaged"] == [] and all(x["files"] == x["whole"] for x in c["lines"]) and lines["versions"]["files"] == 1 and lines["archive"]["files"] == 2 and lines["archive"]["open"] == {"files": 1}, c
    assert q("checked", all=True) == c and q("checked") == {"time": c["time"], "files": 13, "damaged": 0} and ask("trip.vcol", "about")["checked"] == {"time": c["time"], "whole": True}
    # damage: some bytes of a packed file are others. The copy has it whole, and mends it
    b = bytearray(open(at("trip.vcol"), "rb").read())
    raw = open(at("trip", "boat.bin"), "rb").read()
    where = next((bytes(b).find(raw[k:k + 24]) for k in range(150000, 250000, 4999) if bytes(b).find(raw[k:k + 24]) >= 0), -1)
    assert where > 0
    b[where + 3] ^= 0xFF
    put(at("trip.vcol"), bytes(b))
    c = q("check")
    x = [x for x in c["damaged"] if x["path"] == "trip.vcol" and x["copy"]]
    assert len(x) == 1 and x[0]["copy"] == {"folder": 0, "path": "copy/trip.vcol", "where": "copy"} and "boat.bin" in x[0]["parts"], c["damaged"]
    m = Use(p, "file", "trip.vcol")("mend", to="copy/trip.vcol", names=x[0]["parts"])
    assert m == {"taken": len(x[0]["parts"]), "missing": []}, m
    assert not [y for y in q("check")["damaged"] if y["what"] == "archive" and y["copy"]]
    # room that nothing needs
    run("sql", at("example.vcol"), "CREATE TABLE big (t TEXT)")
    Use(p, "pages", "example.vcol")("table_new", table="much", columns=[{"name": "t", "type": "text"}], data=json.dumps([[os.urandom(200).hex()] for _ in range(1000)]).encode())
    run("sql", at("example.vcol"), "DROP TABLE much")
    was = os.path.getsize(at("example.vcol"))
    got = q("tidy")["bytes"]
    assert got >= was - os.path.getsize(at("example.vcol")) > 100000, (got, was)
    # people
    w = q("people")
    who = {x["who"]: x for x in w["files"]}
    assert sorted(w["people"]) == ["anna", "bob"] and who["anna"]["may"] == "all" and who["bob"]["may"] == "nothing" and who["anna"]["parts"] == [["Contracts", "read and write"]] and w["same"] == [], w
    ask("office.vcol", "stop", who="bob", on=True)
    assert [x.get("stopped") for x in q("people")["files"] if x["who"] == "bob"] == [True]
    ask("office.vcol", "stop", who="bob", on=False)
    assert not [x for x in q("people")["files"] if x.get("stopped")]
    refused(Use(p, "places", "office.vcol"), "stop", who="nobody", on=True)
    q("same", who="bob")
    assert [x["who"] for x in q("people")["same"]] == ["bob"]
    # where a table comes from
    run("ver", at("example.vcol"), "init", "-m", "from the shops", "--author", "anna")
    o = ask("example.vcol", "origin", table="sales")
    assert [x["proved"] for x in o] == [True, True, False] and o[0]["what"] == "480 rows" and o[2]["name"] == "from the shops" and o[2]["by"] == "anna", o
    # nobody else writes while files are held; versions of them can be kept
    held = q("hold", files=[{"folder": 0, "path": "example.vcol"}, {"folder": 0, "path": "trip.vcol"}])["hold"]
    r = subprocess.Popen([VCOL, "sql", at("example.vcol"), "INSERT INTO shops VALUES (5, 'Kyiv', NULL)"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    assert r.poll() is None
    Use(p, "versions", "example.vcol")("commit", note="together", author="")
    Use(p, "versions", "trip.vcol")("commit", note="together", author="")
    q("let", hold=held)
    assert r.wait(20) == 0
    refused(q, "let", hold=held)
    assert ask("example.vcol", "what")["changed"] == {"rows": 1}, ask("example.vcol", "what")
    ask("example.vcol", "fetch", to="here.vcol")
    assert ask("here.vcol", "what")["rows"] == 485
    refused(Use(p, "places", "example.vcol"), "fetch", to="here.vcol")
    s.end()


def tools(d):                            # seals, keys, sets, folders as one table and the rest of use/tool.c; no secret comes back
    s, p, at = begin(d)
    fails(-1, lambda: Use(p, "seal", "../k.key")("keygen", to="k.pub"))
    r = Use(p, "seal", "k.key")("keygen", to="k.pub", password="open sesame")
    assert set(r) == {"fingerprint"} and "sesame" not in json.dumps(r), r
    refused(Use(p, "seal", "k.key"), "keygen", to="k2.pub")              # never over one that is there
    refused(Use(p, "seal", "k.txt"), "keygen", to="k2.pub")              # its name would not hide it
    refused(Use(p, "file", "k.key"), "read")
    can = {x["do"]: x for x in Use(p, "seal")("can")}
    assert can["seal"] == {"do": "seal", "changes": True, "long": True} and not can["info"]["changes"], can
    put(at("a.csv"), b"id,x\n" + b"".join(b"%d,v%d\n" % (k, k) for k in range(100)))
    assert run_(["import", at("a.csv"), at("a.vcol")]).returncode == 0
    was = open(at("a.vcol"), "rb").read()
    a, pub, key = Use(p, "seal", "a.vcol"), {"path": "k.pub"}, {"path": "k.key", "password": "open sesame"}
    refused(a, "seal", key=[key], out=at("x"))
    refused(a, "seal", key=at("k.key"))                                  # a whole path is no name here
    a("seal", key=[key])
    i = a("info")
    assert i["number"] >= 1, i
    assert a("check", key=key), i
    refused(a, "check", key={"path": "k.key", "password": "wrong"})
    a("unseal", key=key)
    assert Use(p, "about", "a.vcol")("schema")["columns"][0]["name"] == "id"
    # a signature
    Use(p, "sign", "s.key")("keygen", to="s.pub")
    sign = Use(p, "sign", "a.vcol")
    assert sign("sign", to="a.sig", key={"path": "s.key"}) == {"signature": "a.sig"}
    assert sign("check", to="a.sig", key={"path": "s.pub"})["ok"]
    shutil.copy(at("a.vcol"), at("b.vcol"))
    assert run_(["append", at("b.vcol"), at("a.vcol")]).returncode == 0
    refused(Use(p, "sign", "b.vcol"), "check", to="a.sig", key={"path": "s.pub"})
    # a set of files
    os.mkdir(at("sets"))
    z = Use(p, "set", "sets/all.ptn.lku")
    assert z("write", to="a.vcol", table="t", split={"by": "rows", "rows": 30})["rows"] == 100
    l = z("list")
    assert l["tables"][0]["rows"] == 100 and len(l["files"]) == 4 and d not in json.dumps(l), l
    assert [r["id"] for r in z("read", table="t", start=98, count=5)["data"]] == [98, 99]
    z("append", table="t", rows=[{"id": 100, "x": "new"}])
    assert z("delete", table="t", ids=[0]) == {"rows": 1}
    assert z("export", to="out.vcol", table="t") == {"rows": 100}
    z("pack", files=[{"path": "a.vcol", "name": "second"}])
    assert [t["name"] for t in z("list")["tables"]] == ["t", "second"]
    refused(z, "pack", files=[at("a.vcol")])
    refused(Use(p, "set", "a.vcol"), "list")
    # a folder as one table
    os.mkdir(at("ds"))
    for n in "ab":
        shutil.copy(at("a.vcol"), at("ds/%s.vcol" % n))
    f = Use(p, "folder", "ds")
    f("add", files=["a.vcol", "b.vcol"])
    assert sum(x["rows"] for x in f("list")["files"]) == 200
    refused(f, "add", files=["../a.vcol"])
    f("compact")
    assert len(f("list")["files"]) == 1
    m = Use(p, "many", "")("verify", pattern="*.vcol")
    assert m["bad"] == 0 and m["good"] >= 3 and "a.vcol" in {x["path"] for x in m["files"]}, m
    os.utime(at("out.vcol"), (1e9, 1e9))
    os.mkdir(at("old"))
    t = Use(p, "age", "")
    rule = {"files": "out.vcol", "days": 30, "then": "move", "to": {"path": "old"}}
    assert [x["path"] for x in t("tidy", rules=[rule])["files"]] == ["out.vcol"] and os.path.exists(at("out.vcol"))
    t("tidy", rules=[rule], apply=True)
    assert os.path.exists(at("old/out.vcol")) and not os.path.exists(at("out.vcol"))
    refused(t, "tidy", rules=[{**rule, "to": d}])
    # about a table; trees, graphs
    b = Use(p, "about", "a.vcol")
    assert b("check")["ok"] and b("split", to="part", rows=60) == {"parts": 2} and os.path.exists(at("part-00001.vcol"))
    refused(b, "split", to="part", rows=60)
    assert b("compare", to="part-00000.vcol") is not None
    put(at("g.graphml"), b'<graphml><graph edgedefault="directed"><node id="a"/><node id="b"/><edge source="a" target="b"/></graph></graphml>')
    assert Use(p, "graphs", "g.graphml")("in", to="g.vcol")["rows"] == 1
    col = Use(p, "about", "g.vcol")("schema")["columns"][0]["name"]
    assert len(Use(p, "tree", "g.vcol")("graph", column=col, row=0)["edges"]) == 1
    Use(p, "graphs", "g.vcol")("out", to="g2.graphml")
    assert os.path.exists(at("g2.graphml"))
    assert Use(p, "addons")("list") is not None
    # which file it is, what is said about it, its log
    x = Use(p, "identity", "a.vcol")
    u = x("show")
    assert len(u["uid"]) == 128 and u["kind"] == "data" and u["path"] == "a.vcol", u
    shutil.copy(at("a.vcol"), at("twin.vcol"))
    y = Use(p, "identity", "twin.vcol")
    assert y("show")["uid"] == u["uid"] and y("new")["uid"] != u["uid"] and x("show")["uid"] == u["uid"]
    os.mkdir(at("paper"))
    put(at("paper/one.txt"), b"one")
    Use(p, "archive", "paper.vcol")("pack", to="paper")
    n = Use(p, "descriptions", "paper.vcol")
    refused(Use(p, "descriptions", "a.vcol"), "list", of="files")        # a table is no file system
    assert n("list", of="archive")["objects"] == []
    r = n("save", of="archive", revision=0, objects=[{"kind": "search", "name": "big ones", "text": {"title": "Big ones"}}])
    assert r["revision"] == 1 and n("get", of="archive", number=r["numbers"][0])["text"] == {"title": "Big ones"}, r
    refused(n, "save", of="archive", revision=0, objects=[{"kind": "search", "name": "late"}])
    refused(n, "list", of="archive", path=at("a.vcol"))
    # it belongs to the data: no file of its own on the pages, and only what knows it writes it
    c = Use(p, "config", "paper.vcol")
    assert "paper.avcol" in [f["name"] for f in c("list")["files"]], c("list")
    c("out", name="paper.avcol", to="copy.avcol")
    put(at("copy.vvcol"), b"")
    put(at("copy.fvcol"), b"")
    assert not [f["path"] for f in Use(p, "places", "")("files")["files"] if f["path"].endswith((".avcol", ".vvcol", ".fvcol", ".vcol.log"))]
    for end in ("avcol", "vvcol", "fvcol"):
        refused(Use(p, "file", "copy." + end), "write", data=b"x", replace=True)
        refused(Use(p, "file", "new." + end), "write", data=b"x")
    was = c("aside", name="paper.avcol")["name"]
    assert was.startswith("paper-aside-") and was.endswith(".avcol") and n("list", of="archive")["objects"] == []
    assert c("move", name=was, of="paper.vcol") == {"name": "paper.avcol"} and len(n("list", of="archive")["objects"]) == 1
    assert n("drop", of="archive", revision=1, numbers=r["numbers"])["revision"] == 2
    g = Use(p, "filelog", "a.vcol")
    assert not g("state")["on"] and g("on")["on"] and g("list", **{"from": 0})["whole"]
    assert not g("off")["on"] and not g("discard")["exists"]
    fails(-14, lambda: Use(p, "seal", "a.vcol")("melt"))
    assert not [n for n in os.listdir(at("")) if n.endswith((".tmp", ".new"))]
    s.end()


def terminal(d):                         # vcol tui in a page
    s, p, at = begin(d)
    put(at("a.csv"), b"n,name\n1,ann\n")
    subprocess.run([VCOL, "import", at("a.csv"), at("queue.vcol")], check=True, capture_output=True)
    if not (shutil.which("vcol-tui") or os.path.exists(os.path.join(os.path.dirname(VCOL), "vcol-tui"))):
        p.wait(p.send(37, (1, 1), (2, 1), (3, 100), (4, 30), (5, 0)))      # it says so, and ends
        print("  no program vcol-tui: only that it is missing was tried")
        return s.end()

    def read(no, until, ends=False):       # what the terminal has written so far, until this word is there
        b = b""
        while True:
            for m in p.got[no]:
                f = one(m, 23)
                b += one(f, 3) if f else b""
                assert not one(m, 9), m
                if one(m, 2):
                    assert ends, b[-600:]
                    p.got[no] = []
                    return b
            p.got[no] = []
            if not ends and until in b:
                return b
            m = p.hear()
            i = one(m[1], 1, 0)
            if i in p.got:
                p.got[i].append(m[1])
    a = p.send(37, (1, 1), (2, 1), (3, 100), (4, 30), (5, 0))
    read(a, b"queue.vcol")
    p.send(37, (1, 1), (2, 3), (3, 60), (4, 20))
    read(a, b"queue.vcol")                                                  # drawn once more, narrower. Only what is another letter than before is written: hence a name unlike the other one
    b = p.send(37, (1, 2), (2, 1), (3, 100), (4, 30), (5, 0), (6, "queue.vcol"), (8, 1))
    read(b, b"ann")
    p.send(37, (1, 1), (2, 4))
    read(a, None, ends=True)
    p.send(37, (1, 2), (2, 2), (7, b"\x11"))                             # Ctrl-Q: it ends by itself
    read(b, None, ends=True)
    for f in [(5, 9)], [(5, 0), (6, "../x")], [(5, 0), (6, "none.vcol/..")]:
        try:
            p.wait(p.send(37, (1, 3), (2, 1), (3, 80), (4, 24), *f))
        except Fail:
            continue
        raise AssertionError(f)
    many = [p.send(37, (1, 10 + k), (2, 1), (3, 80), (4, 24), (5, 0)) for k in range(8)]
    try:
        p.wait(p.send(37, (1, 20), (2, 1), (3, 80), (4, 24), (5, 0)))
        raise AssertionError("nine")
    except Fail as e:
        assert "8 terminals" in str(e), e
    read(many[7], b"queue.vcol")
    p.s.close()                                                           # the page goes: so do they
    out = 1
    for _ in range(100):
        out = subprocess.run(["pgrep", "-f", "vcol-tui.*" + re.escape(inside_of(at))], capture_output=True).stdout
        if not out:
            break
        time.sleep(0.1)
    assert not out, out
    s.end()


def drop(d):                             # files from the computer of the person: brought here, opened by everything that opens files, kept, and gone with the page
    import io, sqlite3, zipfile

    def until(f, wait=20):
        end = time.monotonic() + wait
        while not f() and time.monotonic() < end:
            time.sleep(0.05)
        assert f()
    cache = os.path.join(d, "cache")
    s, p, at = begin(d, env={"VCOL_CACHE_DIR": cache})
    left = lambda: [x for x in glob.glob(os.path.join(cache, "drop", "*", "*")) if not x.endswith("lock")]

    def bring(q, name, b, to=None, part=1 << 20):
        a = Use(q, "drop")("begin", name=name, size=len(b), **({"in": to} if to else {}))
        assert a["folder"] == 900 and a["path"] == a["in"] + "/" + name and re.fullmatch("[0-9a-f]{32}", a["in"]), a
        f = Use(q, "drop", a["path"], 900)
        for k in range(0, len(b), part):
            assert f("part", at=k, data=b[k:k + part])["got"] == min(k + part, len(b))
        return a, f("end")
    m = Use(p, "drop")("limits")
    assert m["file"] == 16 << 30 and m["all"] == 32 << 30 and m["files"] == 20000 and m["part"] == 1 << 20 and m["free"] > 0, m
    big = os.urandom((2 << 20) + 77)
    a, e = bring(p, "photos/x/big.bin", big)
    assert e["size"] == len(big) and e["is"] == "file", e
    here = a["in"]
    assert Use(p, "file", a["path"], 900)("read", bytes_=True) == big and len(left()) == 1
    _, e = bring(p, "photos/none.txt", b"", to=here)
    assert e["size"] == 0
    _, e = bring(p, "n.md", b"# Hi\n\nfind the needle\n", to=here)
    assert e["is"] == "file" and e["kind"] == "markdown", e
    # what goes wrong: order, sizes, names
    f = Use(p, "drop")
    b = f("begin", name="w.txt", size=6, **{"in": here})
    w = Use(p, "drop", b["path"], 900)
    refused(w, "part", at=3, data=b"def")
    refused(w, "end")
    refused(w, "keep", to="w.txt")
    w("part", at=0, data=b"abc")
    w("part", at=0, data=b"abc")
    refused(w, "part", at=3, data=b"defg")
    assert w("part", at=3, data=b"def")["got"] == 6 and w("end")["size"] == 6
    refused(w, "part", at=0, data=b"x")
    for name in ("../x", "/etc/x", "a/../../x", "a\\b", "", "s.key", "w.txt", "w.txt/y"):
        assert d not in str(refused(f, "begin", name=name, size=1, **{"in": here})), name
    refused(f, "begin", name="x", size=(16 << 30) + 1)
    refused(f, "begin", name="x", size=-1)
    refused(f, "begin", name="x", size=1, **{"in": "0" * 32})
    for path in (here, here + "/../lock", "lock", "../x", here + "/../../x"):
        refused(Use(p, "file", path, 900), "read", bytes_=True)
    assert [(x["in"], x["files"]) for x in f("list")] == [(here, 4)]
    # what is it?
    z = io.BytesIO()
    with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED) as x:
        x.writestr("a/b.txt", b"in the box")
        x.writestr("../bad.txt", b"no")
    db = os.path.join(d, "one.db")
    c = sqlite3.connect(db)
    c.execute("create table people(id integer primary key, name text)")
    c.executemany("insert into people values(?, ?)", [(k, "name %d" % k) for k in range(500)])
    c.commit()
    c.close()
    subprocess.run([VCOL, "archive", os.path.join(d, "box.vcol"), "pack", at("")], check=True, capture_output=True)
    raw = lambda n: open(os.path.join(d, n), "rb").read()
    dump = b"CREATE TABLE t (id int primary key, n text);\nINSERT INTO t VALUES (1,'a'),(2,'b');\nCREATE VIEW v AS SELECT 1;\n"
    table = b"id,name\n" + b"".join(b"%d,name %d\n" % (k, k) for k in range(5000))
    has = {}
    for name, b, is_ in (("z.zip", z.getvalue(), "zip"), ("one.db", raw("one.db"), "sqlite"), ("box.vcol", raw("box.vcol"), "vcol"), ("d.sql", dump, "dump"), ("t.csv", table, "table")):
        has[name], e = bring(p, name, b, to=here)
        assert e["is"] == is_, (name, e)
    # a .zip as an archive, a database file and a dump as databases
    r = Use(p, "archive", has["z.zip"]["path"], 900)("from", to="z.vcol")
    assert r["files"] == 1 and [n["path"] for n in r["notes"]] == ["../bad.txt"], r
    assert Use(p, "archive", "z.vcol")("read", name="a/b.txt", bytes_=True) == b"in the box"
    refused(Use(p, "archive", has["z.zip"]["path"], 900), "from", to="z.vcol")
    refused(Use(p, "archive", has["t.csv"]["path"], 900), "from", to="no.vcol")
    r = Use(p, "database", has["one.db"]["path"], 900)("from", to="one.vcol")
    assert [(t["table"], t["rows_written"]) for t in r["tables"]] == [("people", 500)], r
    refused(Use(p, "database", has["d.sql"]["path"], 900), "from", to="d.vcol")      # it does not say where it is from
    r = Use(p, "database", has["d.sql"]["path"], 900)("from", to="d.vcol", kind="postgres")
    assert [(t["table"], t["rows_written"]) for t in r["tables"]] == [("t", 2)] and r["other_statements"] == 1, r
    assert os.path.exists(at("d.vcol.import", "other.sql")) and not os.path.exists(at("one.vcol.import"))
    assert d not in str(refused(Use(p, "database", has["t.csv"]["path"], 900), "from", to="no.vcol")) and not os.path.exists(at("no.vcol"))
    import tarfile
    t = io.BytesIO()
    with tarfile.open(fileobj=t, mode="w:gz") as x:
        i = tarfile.TarInfo("a/b.txt")
        i.size = 10
        x.addfile(i, io.BytesIO(b"in the tar"))
    has["t.tar.gz"], e = bring(p, "t.tar.gz", t.getvalue(), to=here)
    assert e["is"] == "tar" and Use(p, "archive", has["t.tar.gz"]["path"], 900)("from", to="tar.vcol")["files"] == 1
    assert Use(p, "archive", "tar.vcol")("read", name="a/b.txt", bytes_=True) == b"in the tar"
    # into the folder of what was brought, too
    q = [(1, "archive"), (2, 900), (3, has["z.zip"]["path"]), (4, json.dumps({"do": "from"})), (5, 900), (6, here + "/z2.vcol")]
    assert used(p.ask(36, *q))["files"] == 1 and Use(p, "archive", here + "/z2.vcol", 900)("read", name="a/b.txt", bytes_=True) == b"in the box"
    # the viewers, the search, and a table
    v = lambda do, *g: json.loads(one(one(p.ask(33, (2, do), *g)[-1], 10, b""), 2, b"null") or b"null")
    st = v(1, (1, 1), (3, 900), (4, has["t.csv"]["path"]), (7, 1))
    assert st["state"]["folder"] == 900 and st["state"]["path"] == has["t.csv"]["path"] and st["state"]["finds"], st
    tab = lambda do, **o: v(2, (1, 1), (11, json.dumps({"do": do, **o})))
    assert tab("find", find="NAME 4999") == {"row": 4999, "column": 1, "name": "name"} and tab("find", find="NAME 4999", case=True) is None
    r = tab("replace", find="name", **{"with": "N"})
    assert r["cells"] == 5000 and r["wrong"] == 0 and r["changed"], r
    tab("save")
    assert Use(p, "file", has["t.csv"]["path"], 900)("read", bytes_=True) == table.replace(b"name ", b"N ")
    v(3, (1, 1), (7, 1))
    # kept: a copy in a folder of the service
    k = Use(p, "drop", has["t.csv"]["path"], 900)
    n = k("keep", to="mine.csv")["bytes"]
    assert n == os.path.getsize(at("mine.csv")) and open(at("mine.csv"), "rb").read() == table.replace(b"name ", b"N ")
    refused(k, "keep", to="mine.csv")
    k("keep", to="mine.csv", replace=True)
    refused(k, "keep", to="mine.vcol")
    refused(k, "keep", to="../out.csv")
    k = Use(p, "drop", has["box.vcol"]["path"], 900)
    assert k("keep", to="box2.vcol")["bytes"] == len(raw("box.vcol")) and subprocess.run([VCOL, "archive", at("box2.vcol"), "test"], capture_output=True).returncode == 0
    assert Use(p, "file", has["box.vcol"]["path"], 900)("read", bytes_=True) == raw("box.vcol")
    # another page: it has none of them in its list; closed, and gone with the page
    q = Page(s, secret=p.secret)
    assert Use(q, "drop")("list") == []
    refused(Use(q, "drop"), "close", **{"in": here})
    b, _ = bring(q, "b.txt", b"b")
    assert len(left()) == 2
    q.close()
    until(lambda: len(left()) == 1)
    f("close", **{"in": here})
    assert left() == [] and f("list") == []
    refused(Use(p, "file", a["path"], 900), "read", bytes_=True)
    # a service that is killed leaves them; the next one takes them away
    bring(p, "c.txt", b"c")
    s.p.kill()
    s.p.wait()
    assert len(left()) == 1
    s, p, at = begin(d, env={"VCOL_CACHE_DIR": cache})
    Use(p, "drop")("limits")
    assert left() == [] and len(glob.glob(os.path.join(cache, "drop", "*"))) == 1
    bring(p, "c.txt", b"c")
    s.end()
    assert glob.glob(os.path.join(cache, "drop", "*")) == []


def cells(d):                            # searching and replacing in the cells of a table that is a file of another program
    s, p, at = begin(d)
    put(at("t.csv"), "id,name,x\n1,Ärger ärger,1.5\n2,\"a,b\",2.5\n12,,3\n".encode())
    put(at("j.json"), b'[{"n":1,"s":"1","b":true},{"n":21,"s":"x1","b":false}]')
    v = lambda do, *g: json.loads(one(one(p.ask(33, (2, do), *g)[-1], 10, b""), 2, b"null") or b"null")
    tab = lambda no, do, **o: v(2, (1, no), (11, json.dumps({"do": do, **o})))
    v(1, (1, 1), (3, 0), (4, "t.csv"), (7, 1))
    spot = lambda a: a and (a["row"], a["column"])
    assert spot(tab(1, "find", find="2")) == (1, 0), tab(1, "find", find="2")
    assert spot(tab(1, "find", find="2", **{"from": {"row": 1, "column": 1}})) == (1, 2)
    assert spot(tab(1, "find", find="2", **{"from": {"row": 2, "column": 0}})) == (2, 0) and tab(1, "find", find="2", **{"from": {"row": 2, "column": 1}}) is None
    assert spot(tab(1, "find", find="2", back=True)) == (2, 0) and spot(tab(1, "find", find="2", back=True, **{"from": {"row": 2, "column": 0}})) == (1, 2)
    assert tab(1, "find", find="2", back=True, **{"from": {"row": 1, "column": 0}}) is None and spot(tab(1, "find", find="ÄRGER")) == (0, 1)
    for o in ({"find": ""}, {"find": "x", "from": 3}, {"find": "x", "from": {"row": 0, "column": 9}}, {"find": "x", "with": "y"}, {}):
        refused(tab, 1, "find", **o)
    r = tab(1, "replace", find="ärger", **{"with": "Öl"})
    assert (r["cells"], r["wrong"]) == (1, 0), r
    r = tab(1, "replace", find="2", column="id", **{"with": "x"})
    assert (r["cells"], r["wrong"]) == (0, 2), r
    r = tab(1, "replace", find="2", column=0, **{"with": "7"})
    assert (r["cells"], r["wrong"]) == (2, 0), r
    tab(1, "save")
    assert open(at("t.csv"), encoding="utf-8").read() == "id,name,x\n1,Öl Öl,1.5\n7,\"a,b\",2.5\n17,,3\n"
    tab(1, "undo")
    tab(1, "undo")
    tab(1, "save")
    assert "Ärger ärger" in open(at("t.csv"), encoding="utf-8").read() and "\n12," in open(at("t.csv"), encoding="utf-8").read()
    v(1, (1, 2), (3, 0), (4, "j.json"), (7, 1))
    tab(2, "change", typed=True, cells=[{"row": r, "column": c, "value": x} for r, c, x in ((0, "n", "42"), (0, "s", "42"), (1, "b", "true"))])
    r = tab(2, "replace", find="1", **{"with": "3"})
    assert (r["cells"], r["wrong"]) == (2, 0), r
    r = tab(2, "replace", find="true", **{"with": "maybe"})
    assert (r["cells"], r["wrong"]) == (0, 2), r
    tab(2, "save")
    assert json.load(open(at("j.json"))) == [{"n": 42, "s": "42", "b": True}, {"n": 23, "s": "x3", "b": True}]
    tab(2, "change", typed=True, cells=[{"row": 0, "column": "n", "value": "none"}])      # JSON takes a text everywhere
    tab(2, "save")
    assert json.load(open(at("j.json")))[0]["n"] == "none"
    # a sheet of Excel: the text and the number are changed, the file stays one that is read
    subprocess.run([VCOL, "import", at("t.csv"), os.path.join(d, "t.vcol")], check=True, capture_output=True)
    subprocess.run([VCOL, "export", os.path.join(d, "t.vcol"), at("t.xlsx")], check=True, capture_output=True)
    v(1, (1, 4), (3, 0), (4, "t.xlsx"), (7, 1))
    assert spot(tab(4, "find", find="a,B")) == (1, 1)
    r = tab(4, "replace", find="12", **{"with": "13"})
    assert (r["cells"], r["wrong"]) == (1, 0), r
    r = tab(4, "replace", find="ä", **{"with": "y" * 20000})           # a cell of Excel has room for 32767 characters: it stays, the others are changed
    assert (r["cells"], r["wrong"]) == (0, 1) and spot(tab(4, "find", find="ärger")) == (0, 1), r
    assert tab(4, "replace", find="a,b", **{"with": "<&>"})["cells"] == 1
    tab(4, "save")
    v(3, (1, 4), (7, 1))
    v(1, (1, 4), (3, 0), (4, "t.xlsx"), (7, 1))
    assert spot(tab(4, "find", find="13")) == (2, 0) and spot(tab(4, "find", find="<&>")) == (1, 1)
    # many rows: the last one is found, and one question never takes long
    put(at("m.csv"), b"id,name\n" + b"".join(b"%d,name %d\n" % (k, k) for k in range(400000)))
    v(1, (1, 3), (3, 0), (4, "m.csv"), (7, 1))
    ask, a, turns = {}, {"row": None, "next": None}, 0
    while a and a["row"] is None:
        t = time.monotonic()
        a = tab(3, "find", find="NAME 399999", **ask)
        assert time.monotonic() - t < 10 and turns < 60
        ask, turns = {"from": a.get("next")}, turns + 1
    assert spot(a) == (399999, 1)
    r = tab(3, "replace", find="name 39", **{"with": "N"})
    assert r["cells"] == 11111, r
    s.end()


def anyfile(d):                          # versions of files that are no Vcol files
    s, p, at = begin(d)
    os.mkdir(at("Folder"))
    old = {"Folder/Letter.docx": [os.urandom(40000), os.urandom(41000), b""], "README": [b"one", b"two", b"three"], "photo.jpg": [os.urandom(900000), os.urandom(10), b"x"]}
    for name, c in old.items():
        put(at(name), c[0])
        os.utime(at(name), (1e9, 1e9))
        v, f = Use(p, "versions", name), Use(p, "file", name)
        b = v("brief")
        assert b["sort"] == "file" and b["versions"] == 0 and b["where"] == os.path.basename(name) + ".kept" and v("is") is False and v("lost") == {"lost": 0}, b
        v("init", note="first")
        assert v("status")["changed"] is False
        put(at(name), c[1])
        assert v("brief")["changes"] == 1 and v("status")["changed"] is True
        v("commit", note="second")
        b = v("brief")
        assert b["versions"] == 2 and b["changes"] == 0 and b["note"] == "second" and b["bytes"] > len(c[1]), b
        assert b["bytes"] == os.path.getsize(os.path.join(at(name) + ".kept", "store.vcol")), b
        k = [x for x in Use(p, "versions", "")("known")["files"] if x["path"] == name]
        assert k == [{"folder": 0, "path": name}], k
        os.rename(at(name), at("aside"))
        k = [x for x in Use(p, "versions", "")("known")["files"] if x["path"] == name]
        assert k == [{"folder": 0, "path": name, "gone": True}], k
        os.rename(at("aside"), at(name))
        os.rename(at(name) + ".kept", at("aside"))
        t = time.monotonic()
        for _ in 1, 2:                    # without its versions it leaves the list, and comes back with them
            assert not [x for x in Use(p, "versions", "")("known")["files"] if x["path"] == name]
        assert time.monotonic() - t < 3
        os.rename(at("aside"), at(name) + ".kept")
        v("brief")
        assert [x for x in Use(p, "versions", "")("known")["files"] if x["path"] == name]
        l = v("list")
        rows = l if isinstance(l, list) else l["versions"]
        assert [(x["version"], x["size"], x["sha256"]) for x in rows] == [(k + 1, len(c[k]), hashlib.sha256(c[k]).hexdigest()) for k in (1, 0)], l
        assert rows[1]["mtime"] == 10 ** 12
        for k in (0, 1):
            assert f("read", inside="@%d:" % (k + 1), bytes_=True) == c[k]
        r = json.loads(one(one(p.ask(33, (1, 7 + len(name)), (2, 1), (4, name), (5, "@1:"))[-1], 10, b""), 2))      # in a viewer
        assert r["state"]["path"] == name and d not in json.dumps(r), r
        x = f("facts", inside="@1:")
        assert x["size"] == len(c[0]) and x["mtime"] == 10 ** 12, x
        put(at(name), c[2])
        v("bring", version=1, was="what was there", note="the first again")
        with open(at(name), "rb") as i:
            assert i.read() == c[0]
        l = v("list")
        rows = l if isinstance(l, list) else l["versions"]
        assert [(x["note"], x["size"]) for x in rows][:2] == [("the first again", len(c[0])), ("what was there", len(c[2]))], l
        v("drop", version=3)
        refused(v, "drop", version=4)
        assert v("brief")["versions"] == 3 and v("verify")["bad"] == 0, v("verify")
        v("export", to=name + ".then", version=2)
        with open(at(name + ".then"), "rb") as i:
            assert i.read() == c[1]
        for do, k in (("merge", {"branch": "x"}), ("branch", {"name": "x"}), ("tables", {"version": 1})):
            assert "without tables" in str(refused(v, do, **k)) or do == "merge"
    h = {x["path"]: x for x in Use(p, "places", "")("files")["files"]}
    assert not [x for x in h if ".kept" in x] and h["README"]["versions"] == 3 and h["README"]["older"] > 0, h
    os.rename(at("README"), at("READ ME.txt"))
    r = Use(p, "versions", "READ ME.txt")
    assert r("lost") == {"lost": 0, "was": "README"} and r("brief")["versions"] == 0
    refused(r, "follow", was="../README")
    r("follow", was="README")
    assert r("brief")["versions"] == 3 and r("lost") == {"lost": 0} and not os.path.exists(at("README.kept"))
    os.remove(at("photo.jpg"))           # deleted: its versions are still there, and bring it back
    v = Use(p, "versions", "photo.jpg")
    b = v("brief")
    l = v("list")
    assert b["gone"] is True and b["versions"] == 3 and (l if isinstance(l, list) else l["versions"]), b
    assert v("show", version=2)["version"] == 2 and refused(v, "status").code < 0
    assert Use(p, "file", "photo.jpg")("read", inside="@2:", bytes_=True) == old["photo.jpg"][1]
    v("bring", version=2, was="x", note="again there")
    with open(at("photo.jpg"), "rb") as i:
        assert i.read() == old["photo.jpg"][1]
    assert "gone" not in v("brief") and v("status")["changed"] is False
    refused(Use(p, "versions", "never.jpg"), "brief")
    subprocess.run([VCOL, "init", at("t.vcol")], check=True, capture_output=True)
    t = Use(p, "versions", "t.vcol")
    t("init", note="a")
    for what in ("cut", "gone"):         # a table file that is damaged, or gone: the whole version takes its place, the damaged one stays beside it
        with open(at("s.csv"), "w") as x:
            x.write("id,city\n" + "".join("%d,Rome\n" % k for k in range(3000)))
        subprocess.run([VCOL, "import", at("s.csv"), at(what + ".vcol")], check=True, capture_output=True)
        v = Use(p, "versions", what + ".vcol")
        v("init", note="whole")
        with open(at(what + ".vcol"), "rb") as x:
            whole = x.read()
        put(at(what + ".vcol"), whole[:len(whole) // 2]) if what == "cut" else os.remove(at(what + ".vcol"))
        b = v("brief")
        assert b["sort"] == "dataset" and b["versions"] == 1 and b["note"] == "whole" and b["damaged" if what == "cut" else "gone"] is True and b["changes"] == (what == "cut"), b
        r = v("bring", version=1, was="x", note="again")
        assert (r or {}).get("aside") == ("cut (damaged).vcol" if what == "cut" else None), r
        assert v("rows", now=True, count=5)["rows"][0][1] == "Rome" and "damaged" not in v("brief"), v("brief")
        if what == "cut":
            with open(at("cut (damaged).vcol"), "rb") as x:
                assert x.read() == whole[:len(whole) // 2]
    with open(at("film.mp4"), "wb") as x:    # a large one tells how far it is, and can be stopped
        for _ in range(30):
            x.write(os.urandom(10 ** 7))
    v = Use(p, "versions", "film.mp4")

    def heard(do, **k):
        a = p.ask(36, (1, "versions"), (2, 0), (3, "film.mp4"), (4, json.dumps({"do": do, **k})))
        return [(one(one(x, 20), 2, 0), one(one(x, 20), 3, 0)) for x in a if one(x, 20) is not None]
    for do, k in (("init", {"note": "a"}), ("bring", {"version": 1, "was": "x", "note": "y"})):
        h = heard(do, **k)
        print("   ", do, [round(100 * a / b) for a, b in h if b])
        h = [a / b for a, b in h if b]
        assert len(h) >= 3 and h == sorted(h), h
    with open(at("film.mp4"), "r+b") as x:
        x.write(os.urandom(299 * 10 ** 6))
    no = p.send(36, (1, "versions"), (2, 0), (3, "film.mp4"), (4, json.dumps({"do": "commit", "note": "no"})))
    time.sleep(0.9)
    t = time.monotonic()
    p.send(CANCEL, (1, no))
    assert "stopped" in str(refused(p.wait, no))
    print("    stopped after %.1f s" % (time.monotonic() - t))
    assert v("brief")["versions"] == 1 and v("verify")["bad"] == 0
    v("commit", note="now")
    assert v("brief")["versions"] == 2 and v("verify")["bad"] == 0
    put(at("broken.vcol"), b"nothing of it")
    refused(Use(p, "versions", "broken.vcol"), "brief")
    with open(at("t.vcol"), "rb") as i:
        assert Use(p, "file", "t.vcol")("read", inside="@1:", bytes_=True)[:4] == i.read()[:4]
    s.end()


def inside_of(at):
    return at("")


TESTS = {f.__name__: f for f in (files, archives, disks, versions, back, tables, flows, doubts, pages_of, beside, users, places, told, tenants, drives, tools, terminal, drop, cells, anyfile)}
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
