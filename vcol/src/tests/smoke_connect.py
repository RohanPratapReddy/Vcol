"""The parts of Vcol that every language reaches as tasks (porting/tools/connect/connect.h), through the Python package: seals, users, live copies, folders of files, mounts, leases, channels, files by
age, nodes of trees and graphs, files on another computer."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import traceback

HOME = tempfile.TemporaryDirectory(prefix="vcol_home_", **({"ignore_cleanup_errors": True} if sys.version_info >= (3, 10) else {}))      # not the file of users of this computer
for what in "DATA", "CONFIG", "STATE":
    os.environ["VCOL_%s_DIR" % what] = os.path.join(HOME.name, what.lower())
    os.mkdir(os.environ["VCOL_%s_DIR" % what], 0o700)
import vcol  # noqa: E402
from vcol import VColio, VcolError  # noqa: E402


def fails(f, *a, word=None, **k):
    try:
        f(*a, **k)
    except (VcolError, ValueError, OSError) as e:
        assert word is None or word in str(e), e
        return e
    raise AssertionError(("no error", f.__name__, a, k))


def make(path, **cols):
    VColio.create(path, cols)
    return path


def column(path, name):
    t = VColio(path)
    try:
        return list(t.read_column(name))
    finally:
        t.close()


def seals():
    make("s.vcol", id=[1, 2, 3])
    fp = vcol.seals("keygen", key="me.key", pub="me.pub")["fingerprint"]
    vcol.seals("keygen", key="you.key", pub="you.pub")
    fails(vcol.seals, "keygen", key="me.key", pub="me.pub")
    assert vcol.seals("info", "s.vcol") == {"sealed": False}
    a = vcol.seals("seal", "s.vcol", key="me.key", name="for you")
    assert a["sealed"] and a["level"] == 1 and a["by"] == [fp] and a["who"] and "for you" in a["attributes"].values(), a
    b = vcol.seals("check", "s.vcol", key="me.pub")
    assert b["proven"] and b["whole"] and b["number"] == a["number"], b
    fails(vcol.seals, "check", "s.vcol", key="you.pub")
    fails(vcol.seals, "seal", "s.vcol", key="me.key", level=3, word="out")
    vcol.seals("seal", "s.vcol", key="me.key", level=3, to=["you.pub"], out="hidden.vcol")
    fails(column, "hidden.vcol", "id")
    o = vcol.seals("open", "hidden.vcol", key="me.pub", own="you.key")
    assert o["level"] == 3 and column(o["name"], "id") == [1, 2, 3], o
    vcol.seals("close", seal=o["seal"])
    fails(vcol.seals, "close", seal=o["seal"], word="no seal")
    make("t.vcol", id=[1, 2, 3])
    vcol.seals("seal", "t.vcol", key={"password": "a long password"}, level=3, out="pw.vcol")
    fails(vcol.seals, "open", "pw.vcol", key={"password": "another one"})
    vcol.seals("unseal", "pw.vcol", key={"password": "a long password"}, out="plain.vcol")
    assert column("plain.vcol", "id") == [1, 2, 3]
    fails(vcol.seals, "seal", "s.vcol", key="me.key", colour="red", word="colour")
    fails(vcol.seals, "melt", "s.vcol", word="keygen")


def users():
    for k in ("a", "b"):
        vcol.seals("keygen", key=k + ".key", pub=k + ".pub")
    u = lambda do, path=None, **k: vcol.users(do, path, key="a.key", **k)
    assert vcol.users("place")["exists"] is False
    fails(u, "list")
    u("init")
    ann = u("add", name="ann", email="ann@example.org", password="first Password 1", must_change=False)["idx"]
    bob = u("add", name="bob", password="second Password 2", must_change=True)["idx"]
    names = [x["name"] for x in u("list")]
    assert names == ["ann", "bob"], names
    assert u("check", user="ann", password="first Password 1") == {"idx": ann, "change": False}
    assert u("check", user="bob", password="second Password 2")["change"] is True
    x, y = fails(u, "check", user="ann", password="wrong"), fails(u, "check", user="nobody", password="wrong")
    assert str(x) == str(y), (x, y)                                    # nobody learns which names there are
    u("set", user="ann", active=False)
    fails(u, "check", user="ann", password="first Password 1")
    assert len(u("list", user=bob)) == 1
    u("provider", name="work", issuer="https://id.example.org", client_id="vcol")
    assert [p["name"] for p in u("providers")] == ["work"]
    u("remove_provider", name="work")
    assert u("providers") == []
    u("remove", user="bob")
    vcol.users("rekey", key="a.key", new_key="b.key")
    fails(u, "list")
    assert [x["name"] for x in vcol.users("list", key="b.key")] == ["ann"]


def replica():
    db = vcol.Db("one.vcol", create=True)
    db.exec("create table t (id integer primary key, a text)")
    db.exec("insert into t values (1, 'x')")
    vcol.replica("init", "one.vcol", node="one")
    at = os.path.abspath("r.sock")
    s = vcol.replica("serve", "one.vcol", socket=at)["replica"]
    f = vcol.replica("follow", "two.vcol", node="two", socket=at)["replica"]
    end = time.time() + 30
    while time.time() < end:
        r = {x["replica"]: x for x in vcol.replica("list")}
        if r[f]["connected"] and r[s]["copies"] == 1 and os.path.exists("two.vcol"):
            break
        assert not r[f]["ended"], r
        time.sleep(0.05)
    db.exec("insert into t values (2, 'y')")
    p = vcol.replica("status", "one.vcol")
    assert p["role"] == "primary", p
    end = time.time() + 30
    while time.time() < end:
        try:
            with vcol.Db("two.vcol", read_only=True) as c:
                n = c.exec("select count(*) from t")["rows"][0][0]
            if n == 2:
                break
        except VcolError:
            pass
        time.sleep(0.05)
    assert n == 2
    vcol.replica("stop", replica=f)
    vcol.replica("stop", replica=s)
    assert vcol.replica("list") == []
    fails(vcol.replica, "stop", replica=s, word="no replica")
    vcol.replica("promote", "two.vcol")
    assert vcol.replica("status", "two.vcol")["role"] == "primary"
    db.close()


def folder():
    for day, ids in (("2026-12-29", [1, 2]), ("2026-12-30", [3, 4, 5])):
        name = vcol.folder("name", values={"day": day, "region": None})["name"]
        os.makedirs("ds/" + name)
        make("ds/%s/a.vcol" % name, id=ids, price=[x * 1.5 for x in ids])
    a = vcol.folder("files", "ds")
    assert a["found"] == 2 and [x["values"]["day"] for x in a["files"]] == ["2026-12-29", "2026-12-30"] and a["files"][0]["values"]["region"] is None, a
    b = vcol.folder("files", "ds", where=[["day", ">=", "2026-12-30"]])
    assert b["found"] == 2 and len(b["files"]) == 1, b
    r = vcol.folder("add", "ds", files=[x["path"] for x in a["files"]], id="d1", digest=True)
    assert r == {"state": 1, "known": False} and vcol.folder("add", "ds", files=[a["files"][0]["path"]], id="d1")["known"] is True
    q = vcol.folder("read", "ds", columns=["id"], where=[["price", ">", 3]], sort="id desc", most=2)
    assert q["found"] == 3 and [x["id"] for x in q["data"]] == [5, 4], q
    fails(vcol.folder, "remove", "ds", files=[a["files"][0]["path"]], if_state=7)
    assert vcol.folder("list", "ds")["files"][0]["sha256"]
    # a file of a dataset stays, whatever the rule says, also from a folder above or below it
    make("old.vcol", id=[1])
    os.makedirs("logs/deep")
    for f in ("logs/x.vcol", "logs/deep/y.vcol", "logs/new.vcol"):
        shutil.copy("old.vcol", f)
    for f in ("logs/x.vcol", "logs/deep/y.vcol", "ds/" + a["files"][0]["path"], "ds/" + a["files"][1]["path"]):
        os.utime(f, (1e9, 1e9))
    for at in ("ds", "ds/day=2026-12-29"):
        t = vcol.tidy(at, [{"files": "**.vcol", "days": 30, "then": "remove"}], apply=True)["files"]
        assert t and all(not x["done"] and "dataset" in x["error"] for x in t), t
    rule = [{"files": "**.vcol", "days": 30, "then": "move", "to": "kept"}]
    t = vcol.tidy("logs", rule)["files"]
    assert sorted(x["path"] for x in t) == ["deep/y.vcol", "x.vcol"] and not any(x["done"] or x["error"] for x in t) and os.path.exists("logs/x.vcol"), t
    t = vcol.tidy("logs", rule, apply=True)["files"]
    assert all(x["done"] for x in t) and os.path.exists("kept/deep/y.vcol") and not os.path.exists("logs/x.vcol") and os.path.exists("logs/new.vcol"), t
    vcol.partitions("write", "kept/set.ptn.lku", table="t", rows=[{"a": 1}])
    t = vcol.tidy("kept", [{"files": "x.vcol", "days": 0, "then": "remove"}], apply=True)["files"]
    assert t[0]["error"] and os.path.exists("kept/x.vcol"), t
    t = {x["path"]: x for x in vcol.tidy("kept", [{"files": "**", "days": 0, "then": "remove"}], apply=True)["files"]}
    assert "Config.vcol" not in t or t["Config.vcol"]["error"], t
    assert os.path.exists("kept/Config.vcol") and len(vcol.partitions("read", "kept/set.ptn.lku", table="t")["data"]) == 1
    fails(vcol.tidy, "logs", [{"files": "*", "days": 1, "then": "burn"}], word="then")
    n = vcol.folder("compact", "ds")["merged"]
    v = vcol.folder("vacuum", "ds", older_ms=0)
    assert n >= 0 and os.path.exists("ds/" + a["files"][0]["path"]), v


def leases():
    a = vcol.lease("take", "job", ms=60000)
    fails(vcol.lease, "take", "job", ms=1000)
    b = vcol.lease("renew", lease=a["lease"], ms=90000)
    assert b["token"] == a["token"] and b["until_ms"] > a["until_ms"]
    vcol.lease("check", lease=a["lease"])
    vcol.lease("drop", lease=a["lease"])
    c = vcol.lease("take", "job", ms=30)
    assert c["token"] > a["token"]
    time.sleep(0.06)
    fails(vcol.lease, "check", lease=c["lease"])
    d = vcol.lease("take", "job", ms=1000)["lease"]
    vcol.lease("drop", lease=c["lease"])                               # the late one takes nothing away from the new one
    vcol.lease("check", lease=d)
    vcol.lease("drop", lease=d)


def channels():
    c = vcol.channel("new", size=2)["channel"]
    w = [vcol.work("channel", command={"do": "receive", "channel": c}) for _ in range(20)]
    for k in range(20):
        vcol.channel("send", channel=c, value={"n": k, "t": "é"})
    assert sorted(x.result(timeout=60)["value"]["n"] for x in w) == list(range(20))
    fails(vcol.channel, "receive", channel=c, ms=0, word="nothing")
    vcol.channel("send", channel=c, value=[1, 2.5, None])
    vcol.channel("send", channel=c)
    fails(vcol.channel, "send", channel=c, value=1, ms=0, word="full")
    vcol.channel("close", channel=c)
    assert [vcol.channel("receive", channel=c) for _ in range(3)] == [{"value": [1, 2.5, None]}, {"value": None}, {"closed": True}]
    w = vcol.channel("new")["channel"]
    late = vcol.work("channel", command={"do": "receive", "channel": w})
    vcol.channel("free", channel=w)                                    # who waits is told
    try:
        assert late.result(timeout=60) == {"closed": True}
    except VcolError as e:
        assert "no channel" in str(e), e
    vcol.channel("free", channel=c)


def machines():
    m = {"states": [{"id": "new", "start": True}, {"id": "waiting", "exit": "bye", "enter": "hi"}, {"id": "paid", "end": True}, {"id": "lost"}, {"id": "never"}],
         "transitions": [{"source": "new", "target": "waiting", "event": "order"}, {"source": "waiting", "target": "paid", "event": "pay", "guard": "enough", "action": "book"},
                         {"source": "waiting", "goes": "previous", "event": "pay"}, {"source": "waiting", "target": "new", "on": "time", "after": 60 * 10**9}, {"source": "waiting", "target": "lost", "on": "value", "value": "gone"}],
         "events": [{"id": "order"}, {"id": "pay"}], "functions": [{"id": "enough", "for": "guard"}, {"id": "book", "for": "action"}, {"id": "hi", "for": "enter"}, {"id": "bye", "for": "exit"}]}
    VColio.create("m.vcol", {"id": [1, 2], "m": {"kind": "machine", "values": [m, None]}})
    n = lambda **k: vcol.machine("next", "m.vcol", column="m", **k)
    a = n(event="order")
    assert a["state"] == "new" and not a["end"] and [x["state"] for x in a["fits"]] == ["waiting"] and a["fits"][0]["enter"] == "hi", a
    a = n(state="waiting", event="pay", previous="new")["fits"]
    assert [(x["guard"], x["state"], x["action"], x["exit"]) for x in a] == [("enough", "paid", "book", "bye"), (None, "new", None, "bye")], a
    assert n(state="waiting", value="gone")["fits"][0]["state"] == "lost" and n(state="waiting", value="here")["fits"] == []
    assert n(state="waiting", waited_ms=59999)["fits"] == [] and n(state="waiting", waited_ms=60000)["fits"][0]["state"] == "new"
    assert n(state="paid")["end"] is True and n(event="pay")["fits"] == []
    assert vcol.machine("doubts", "m.vcol", column="m")["states"] == ["never"]
    assert n(row=1) is None
    fails(n, event="fly", word="fly")
    fails(n, row=9, word="row 9")
    fails(n, event="pay", value=3, word="one reason")
    fails(vcol.machine, "next", "m.vcol", column="id", word="state machines")


def graphs():
    open("t.json", "w").write(json.dumps({"name": "a", "size": 1, "children": [{"name": "b", "size": 2, "children": [{"name": "d", "size": 4}]}, {"name": "c", "size": 3}]}))
    assert vcol.graphs("in", "t.vcol", from_="t.json", format="nested")["rows"] == 1
    fails(vcol.graphs, "in", "t.vcol", from_="t.json", format="nested", word="already")
    vcol.graphs("in", "t.vcol", from_="t.json", format="nested", append=True)
    n = lambda do, **k: vcol.nodes(do, "t.vcol", column="tree", **{"row": 1, **k})
    t = n("tree")["nodes"]
    assert len(t) == 4 and t[0]["parent"] == -1 and t[0]["depth"] == 0, t
    kids = n("children", node=0)["nodes"]
    assert len(kids) == 2 and n("children")["nodes"] == [0], kids
    assert n("subtree", node=0)["nodes"] == [0, 1, 2, 3] and sum(len(n("subtree", node=k)["nodes"]) for k in kids) == 3
    assert sorted(n("values", field="size")["values"]) == [1, 2, 3, 4]
    assert len(n("values", field="size", first=1, count=2)["values"]) == 2 and n("values", field="size", first=99)["values"] == []
    fails(n, "values", field="colour", word="colour")
    fails(n, "subtree", node=77, word="77")
    fails(n, "tree", row=2)
    vcol.graphs("out", "t.vcol", to="back.json", format="nested", first=0, count=1)
    assert json.load(open("back.json")), "empty"
    fails(vcol.graphs, "out", "t.vcol", to="back.json", format="nested")
    open("e.csv", "w").write("source,target,w\na,b,1\nb,c,2\na,c,3\n")
    make("n.vcol", id=["a", "b", "c", "z"], size=[1, 2, 3, 4])
    vcol.graphs("of", "g.vcol", edges="e.csv", nodes="n.vcol", directed=True)
    g = vcol.nodes("graph", "g.vcol", column="graph")
    assert g["directed"] is True and len(g["edges"]) == 3 and [x["key"] for x in g["nodes"]] == ["a", "b", "c", "z"] and g["nodes"][3]["fields"]["size"] == 4, g
    near = vcol.nodes("near", "g.vcol", column="graph", node=0)["edges"]
    assert sorted(x["node"] for x in near) == [1, 2], near
    assert "fields" not in vcol.nodes("graph", "g.vcol", column="graph", fields=["none"])["nodes"][0]
    vcol.graphs("out", "g.vcol", to="g.graphml")
    vcol.graphs("in", "g2.vcol", from_="g.graphml")
    assert len(vcol.nodes("graph", "g2.vcol", column="graph")["edges"]) == 3
    open("p.csv", "w").write("id,parent,name\n1,,root\n2,1,leaf\n")
    vcol.graphs("tree", "p.vcol", parents="p.csv")
    assert len(vcol.nodes("tree", "p.vcol", column="tree")["nodes"]) == 2
    fails(vcol.graphs, "in", "x.vcol", from_="missing.json", format="nested")
    fails(vcol.graphs, "in", "x.vcol", from_="t.json", format="dot", word="format")


def files():
    os.makedirs("f/deep")
    for k in range(60):
        make("f/%s%02d.vcol" % ("deep/" if k % 2 else "", k), id=list(range(k + 1)))
    r = vcol.files("count", "f")
    assert (r["good"], r["bad"]) == (60, 0) and sum(x["rows"] for x in r["files"]) == 60 * 61 // 2 and [x["path"] for x in r["files"]] == sorted(x["path"] for x in r["files"]), r
    assert vcol.files("count", "f", pattern="deep/*.vcol")["good"] == 30
    b = bytearray(open("f/02.vcol", "rb").read())
    b[-40] ^= 1
    open("f/02.vcol", "wb").write(b)
    r = vcol.files("verify", "f")
    assert r["bad"] == 1 and [x["path"] for x in r["files"] if x["error"]] == [os.path.join("f", "02.vcol")], r
    r = vcol.files("digest", paths=["f/00.vcol", "none.vcol", "f/deep/01.vcol"])
    import hashlib
    assert r["files"][0]["sha256"] == hashlib.sha256(open("f/00.vcol", "rb").read()).hexdigest() and r["files"][1]["error"] and r["good"] == 2, r
    assert vcol.files("check", "f", pattern="no*")["files"] == []
    fails(vcol.files, "check", word="paths")


def about():
    make("a.vcol", id=[1, 2, 3], email=["ann@example.org", "bob@example.org", "cy@test.net"])
    make("b.vcol", id=[1, 2, 3], email=["x", "y", "z"], extra=[1.5, 2.5, 3.5])
    s = vcol.about("schema", "a.vcol")["columns"]
    assert [c["name"] for c in s] == ["id", "email"], s
    assert {c["name"]: c["personal"] for c in vcol.about("personal", "a.vcol")["columns"]}["email"] == "email"
    assert "extra" in json.dumps(vcol.about("compare", "a.vcol", with_="b.vcol"))
    c = vcol.about("check", "a.vcol", schema=s)
    assert c["ok"] and c["rows"] == 3, c
    assert not vcol.about("check", "b.vcol", schema=[{"name": "email", "type": "i8"}])["ok"]
    assert vcol.about("advice", "a.vcol")["advice"] is None
    t = VColio("a.vcol")
    for k in range(20):
        t.append({"id": [k], "email": ["n@example.org"]})
    t.close()
    assert vcol.about("advice", "a.vcol")["advice"] == "compact"
    assert vcol.tidy(".", [{"files": "a.vcol", "days": 0, "then": "compact"}], apply=True)["files"][0]["done"]
    assert vcol.about("advice", "a.vcol")["advice"] is None
    assert vcol.about("split", "a.vcol", to="part", rows=10)["parts"] == 3 and column("part-00002.vcol", "id") == [17, 18, 19]
    with vcol.Db("d.vcol", create=True) as d:
        d.exec("create table t (id integer)")
    note = lambda: vcol.about("note", "d.vcol", table="t")["note"]
    assert note() is None
    vcol.about("set_note", "d.vcol", table="t", note={"title": "\u00e9", "n": [1, None]})
    assert note() == {"title": "\u00e9", "n": [1, None]}
    vcol.work("about", command={"do": "set_note", "path": "d.vcol", "table": "t", "note": None}).result()
    assert note() is None
    make("u.vcol", id=[1, 2, 3])
    t = VColio("u.vcol")
    t.append({"id": [4]})
    t.close()
    r = vcol.about("undo", "u.vcol")
    assert "rescue" in r and column("u.vcol", "id") == [1, 2, 3], r
    assert len(vcol.about("keygen", key="k.key", pub="k.pub")["fingerprint"]) == 64
    vcol.work("sign", "u.vcol", key="k.key").result()
    fails(vcol.about, "domain", "a.vcol", column="nix", name="example.org", word="nix")
    if os.name != "nt":
        p = subprocess.run([sys.executable, "-c", "import vcol, os, signal; vcol.work('about', command={'do': 'crash', 'to': 'crash.txt'}).result(); os.kill(os.getpid(), signal.SIGSEGV)"])
        assert p.returncode and os.path.getsize("crash.txt") > 100
    vcol.addon("list")
    fails(vcol.addon, "add", word="list")


def far(program):
    if not program:
        return
    os.makedirs("data")
    make("data/big.vcol", id=list(range(200000)))
    open("clients.txt", "w").write(vcol.seals("keygen", key="c.key", pub="c.pub", strong=True)["fingerprint"] + " r\n")
    vcol.seals("keygen", key="srv.key", pub="srv.pub", strong=True)
    import socket
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        at = "127.0.0.1:%d" % s.getsockname()[1]
    p = subprocess.Popen([program, "net", "serve", "data", "--key", "srv.key", "--clients", "clients.txt", "--listen", at], stderr=subprocess.DEVNULL)
    try:
        end = time.time() + 30
        while True:
            try:
                f = vcol.far("open", address=at, key="c.key", server="srv.pub", path="big.vcol")
                break
            except VcolError:
                assert time.time() < end and p.poll() is None
                time.sleep(0.1)
        assert column(f["name"], "id")[-1] == 199999
        vcol.far("close", far=f["far"])
        fails(column, f["name"], "id")
        fails(vcol.far, "open", address=at, key="c.key", server="srv.pub", path="none.vcol")
        out = subprocess.run([program, "net", "cat", at, "big.vcol", "--key", "c.key", "--server", "srv.pub", "-n", "2", "--json"], capture_output=True, text=True)
        assert out.returncode == 0 and out.stdout.count('"id"') == 2, out
    finally:
        p.terminate()
        p.wait()


def mounts():
    vcol.FileSystem.make("disk.vcol")
    at = os.path.abspath("at")
    os.mkdir(at)
    if not (os.path.exists("/dev/fuse") and shutil.which("fusermount3")):
        return
    try:
        m = vcol.mount("open", "disk.vcol", at=at)["mount"]
    except VcolError as e:                                             # a container may have the device and yet no right to it
        print("  not mounted here:", e)
        return
    with open("at/hello.txt", "w") as f:
        f.write("hi")
    os.mkdir("at/deep")
    l = vcol.mount("list")
    assert [x["mount"] for x in l] == [m] and os.path.ismount(at), l
    vcol.mount("close", mount=m)
    assert not os.path.ismount(at) and os.listdir(at) == []
    m = vcol.mount("open", "disk.vcol", at=at, read_only=True)["mount"]
    try:
        with open("at/hello.txt") as f:
            assert f.read() == "hi"
        try:
            open("at/new.txt", "w").close()
        except OSError:
            pass
        else:
            raise AssertionError("it was written")
    finally:
        vcol.mount("close", mount=m)


def main():
    program = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else shutil.which("vcol")
    parts = [seals, users, folder, leases, channels, machines, graphs, about, files] + ([replica, mounts] if os.name != "nt" else [])
    bad = 0
    with tempfile.TemporaryDirectory(prefix="vcol_connect_") as d:
        for f in [f for f in parts + [far] if not sys.argv[2:] or f.__name__ in sys.argv[2:]]:
            os.makedirs(os.path.join(d, f.__name__))
            os.chdir(os.path.join(d, f.__name__))
            try:
                f(program) if f is far else f()
                print("ok", f.__name__, flush=True)
            except Exception:
                bad += 1
                traceback.print_exc()
        os.chdir(d)
        vcol.lease("take", "left", ms=60000)                          # what is still open ends with the program
        os.chdir(os.path.dirname(d))
    sys.exit(bad)


if __name__ == "__main__":
    main()
