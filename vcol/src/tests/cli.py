"""The program vcol, command by command: python cli.py PATH_OF_VCOL [WRAPPER ...]     (WRAPPER: for example valgrind -q --error-exitcode=99 --leak-check=full)

Only the standard library is needed. Works in a folder of its own below $TMPDIR."""
import hashlib
import json, os, re, shutil, signal, socket, subprocess, sys, tempfile, threading, time, zipfile
from concurrent.futures import ThreadPoolExecutor

VCOL = os.path.abspath(sys.argv[1])
WRAP = sys.argv[2:]
WINDOWS = os.name == "nt"
OK, NONE, USAGE, FAIL, NOTFOUND, BUSY, CORRUPT, PERM, DATA = range(9)


class T:
    """a folder, and calls of the program in it"""

    def __init__(self, base, name):
        self.dir = os.path.join(base, name)
        os.mkdir(self.dir)

    def __call__(self, *args, code=OK, data=None, env=None, raw=False, idle=False):
        e = dict(os.environ, **(env or {}))
        r = subprocess.run([*WRAP, VCOL, *args], cwd=self.dir, input=data.encode() if isinstance(data, str) else data if data is not None else b"", capture_output=True, env=e, timeout=600)
        self.err = r.stderr.decode("utf-8", "replace")
        assert "did nothing here" not in self.err and "was not used" not in self.err or idle, self.err
        assert r.returncode in (code if isinstance(code, tuple) else (code,)), "vcol %s: ended with %d, not %s\n%s%s" % (" ".join(args), r.returncode, code, r.stdout.decode("utf-8", "replace"), self.err)
        return r.stdout if raw else r.stdout.decode("utf-8")

    def rows(self, *args, **kw):
        return [json.loads(x) for x in self(*args, "--json", **kw).splitlines()]

    def path(self, name):
        return os.path.join(self.dir, name)

    def exists(self, name):
        return os.path.lexists(self.path(name))

    def write(self, name, text):
        with open(self.path(name), "wb") as f:
            f.write(text if isinstance(text, bytes) else text.encode())


CSV = 'id,name,price,note\n1,Ann,9.5,first\n2,Bob,12.25,\n3,"M\u00fcller, K",100,"say ""hi"""\n4,\u0414\u0438\u043c\u0430,7,x\n'


def usage(v):
    assert "cat" in v("help") and "vcol cat" in v("help", "cat") and v("version").startswith("vcol ")
    v(code=USAGE)
    v("hed", "x", code=USAGE)
    assert "'head'" in v.err
    v("cat", code=USAGE)
    v("cat", "--nope", "x", code=USAGE)
    v("cat", "missing.vcol", code=NOTFOUND)
    v("sql", "missing.vcol", "SELECT 1", code=NOTFOUND)
    names = re.findall(r"^  (\w+) ", v("help"), re.M)
    assert len(names) > 45
    for n in names:
        assert ("vcol " + n) in v("help", n)
        assert v("__complete", "=" + n[:2]).split().count(n) == 1
    assert "--where" in v("__complete", "=--wh", "cat")
    for s in "bash", "zsh", "fish", "powershell":
        assert "__complete" in v("completion", s)
    assert json.loads(v("version", "--all").splitlines()[-1])["read"] is True
    v("icon", "maybe", code=USAGE)
    if sys.platform.startswith("linux"):
        e = {"XDG_DATA_HOME": v.path("share")}
        kind, logo = v.path("share/mime/packages/vcol.xml"), v.path("share/icons/hicolor/scalable/mimetypes/application-x-vcol.svg")
        assert v("icon", env=e) == "off\n"
        for _ in range(2):
            v("icon", "on", env=e)
        assert "update-mime-database" in v.err and v("icon", "state", env=e) == "on\n" and "*.vcol" in open(kind).read()
        source = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../packaging/logo/vcol.svg")
        assert not os.path.exists(source) or open(source, "rb").read() == open(logo, "rb").read()
        for _ in range(2):
            v("icon", "off", env=e)
        assert v("icon", env=e) == "off\n" and not os.path.exists(kind) and not os.path.exists(logo)
        v("icon", "on", env={"XDG_DATA_HOME": "", "HOME": ""}, code=NOTFOUND)
        menu, prog = v.path("share/applications/vcol.desktop"), v.path("share/mime/packages/vcol-app.xml")
        v("icon", "app", env=e)
        assert "update-desktop-database" in v.err and v("icon", "state", env=e) == "app\n" and "*.qvcol" in open(prog).read()
        text = open(menu).read()
        assert 'Exec="%s" app --browser %%F\n' % os.path.realpath(VCOL) in text and "MimeType=application/x-vcol;application/x-vcol-programs;\n" in text
        if shutil.which("desktop-file-validate"):
            subprocess.run(["desktop-file-validate", menu], check=True)
        os.remove(menu)
        assert v("icon", env=e) == "on\n"
        v("icon", "app", env=e)
        for _ in range(2):
            v("icon", "off", env=e)
        assert v("icon", env=e) == "off\n" and not any(map(os.path.exists, (menu, prog, kind, logo)))


def look(v):
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol")
    v("import", "p.csv", "p.vcol", code=DATA)
    rows = v.rows("cat", "p.vcol")
    assert [r["name"] for r in rows] == ["Ann", "Bob", "M\u00fcller, K", "\u0414\u0438\u043c\u0430"] and rows[1]["note"] is None and rows[2]["note"] == 'say "hi"'
    assert v("cat", "p.vcol", "--tsv").splitlines()[2] == "2\tBob\t12.25\t\\N"
    assert v("cat", "p.vcol", "--csv").splitlines()[2:4] == ["2,Bob,12.25,", '3,"M\u00fcller, K",100.0,"say ""hi"""']
    assert v("cat", "p.vcol", "--csv", "--no-header", "-c", "id").split() == ["1", "2", "3", "4"]
    assert "null" in v("cat", "p.vcol", "--grid")
    assert len(v.rows("head", "-2", "p.vcol")) == 2 and v.rows("tail", "-1", "p.vcol")[0]["id"] == 4 and v.rows("cat", "p.vcol", "--skip", "1", "-m", "1")[0]["id"] == 2
    assert len(v.rows("head", "p.vcol", "--sample", "-n", "3")) == 3
    assert [r["row"] for r in v.rows("find", "p.vcol", "-w", "price >= 9 and price < 50")] == [0, 1]
    assert [r["id"] for r in v.rows("cat", "p.vcol", "-w", "id = 1 or id = 4")] == [1, 4]
    assert [r["id"] for r in v.rows("cat", "p.vcol", "-w", "note is null")] == [2] and [r["id"] for r in v.rows("cat", "p.vcol", "-w", "id between 2 and 3")] == [2, 3]
    assert [r["id"] for r in v.rows("cat", "p.vcol", "-w", "name ^= A")] == [1] and [r["id"] for r in v.rows("cat", "p.vcol", "-w", "id gt 1", "-w", "id lt 3")] == [2]
    v("find", "p.vcol", "-w", "id = 99", code=NONE)
    v("cat", "p.vcol", "-w", "id =", code=USAGE)
    v("cat", "p.vcol", "-w", "zz = 1", code=DATA)
    assert [r["id"] for r in v.rows("grep", "-i", "^ANN|\u0438", "p.vcol")] == [1, 4]
    assert [r["id"] for r in v.rows("grep", "[A-C]o+b$", "p.vcol")] == [2] and [r["id"] for r in v.rows("grep", "-F", "12.25", "p.vcol")] == [2]
    assert v("grep", "--count", "-v", "zzz", "p.vcol").strip() == "4"
    v("grep", "zzz", "p.vcol", code=NONE)
    v("grep", "(", "p.vcol", code=USAGE)
    v("grep", "[a", "p.vcol", code=USAGE)
    assert v.rows("wc", "p.vcol")[0]["rows"] == 4 and v.rows("wc", "p.vcol", "-w", "id > 2")[0]["rows"] == 2
    assert [c["column"] for c in v.rows("schema", "p.vcol")] == ["id", "name", "price", "note"]
    assert v.rows("ls", ".")[0]["kind"] == "table" and v.rows("file", "p.vcol")[0]["kind"] == "vcol: table"
    v("file", "p.csv", code=NONE)
    v("code", "p.vcol", code=DATA)
    code = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))), ".dmp", "conformance", "code.vcol")
    if os.path.exists(code):
        out = v("code", code)
        assert out.splitlines()[0] == "row 0" and "Shop.total  23 words, at most 3 values" in out and "another language" in out, out
        out = v("code", code, "Shop.total", "--row", "0")
        assert "next -> 13" in out and "get attribute  prices" in out and "const  method Shop.total.<lambda>" in out and "catch 3 .. 6 -> 17" in out, out
        assert v("code", code, "Shop.total", "--touches", "--row", "0").splitlines() == ["attributes and methods", "  prices"]
        v("code", code, "nobody", code=NONE)
        v("code", code, "--row", "9", code=USAGE)
    assert json.loads(v("stat", "p.vcol", "--json"))["rows"] == 4 and v.rows("du", "p.vcol")[0]["bytes"] == os.path.getsize(v.path("p.vcol"))
    v("cat", "p.vcol", "-o", "p.vcol", code=USAGE)
    v("cat", "p.vcol", "-o", "out.csv", "--csv")
    assert open(v.path("out.csv"), encoding="utf-8").read().startswith("id,name")
    assert v("get", "p.vcol", "-c", "name", "--row", "1") == "Bob"
    v("get", "p.vcol", "-c", "note", "--row", "1", code=NONE)
    v("get", "p.vcol", "-c", "name", "--row", "9", code=USAGE)
    assert "library" in (v("wc", "p.vcol", "--metrics") and v.err)
    v.write("bad.vcol", "this is no table")
    v("cat", "bad.vcol", code=CORRUPT)


def change(v):
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol", "--optimize", "2")
    assert v.rows("ls", ".")[0]["kind"] == "table"
    v("set", "p.vcol", "price=1.5", "note:=null", "-w", "id = 1", "--keep", "--label", "one")
    assert v.rows("cat", "p.vcol")[0] == {"id": 1, "name": "Ann", "price": 1.5, "note": None}
    assert v.rows("log", "p.vcol")[0]["label"] == "one" and v.rows("cat", "p.vcol", "--at", "1")[0]["price"] == 9.5
    v("rm", "p.vcol", "-w", "id = 2", code=USAGE)
    assert len(v.rows("cat", "p.vcol")) == 4
    v("rm", "p.vcol", "-w", "id = 2", "--dry-run")
    v("rm", "p.vcol", "-w", "id = 2", "--keep")
    assert [r["id"] for r in v.rows("cat", "p.vcol")] == [1, 3, 4]
    assert json.loads(v("diff", "p.vcol", "--from", "1"))["rows_removed"] == [1]
    v("restore", "p.vcol", "1", "--keep")
    assert [r["price"] for r in v.rows("cat", "p.vcol")] == [9.5, 12.25, 100, 7]
    v("versions", "p.vcol", "--pack")
    v("versions", "p.vcol", "--drop-before", "99", "-y")
    v("fold", "p.vcol")
    v("set", "p.vcol", "price=abc", "--all", "-y", code=DATA)
    v("set", "p.vcol", "price", "--all", "-y", code=USAGE)
    v("set", "p.vcol", "price=1", code=USAGE)
    v("append", "p.vcol", data='{"id":9,"name":"Neu","price":3}\n')
    assert v.rows("tail", "-1", "p.vcol")[0] == {"id": 9, "name": "Neu", "price": 3, "note": None}
    v("append", "p.vcol", "--key", "id", data="id,name,price,note\n9,Alt,4,\n")
    assert [r["name"] for r in v.rows("tail", "-1", "p.vcol")] == ["Alt"] and v.rows("wc", "p.vcol")[0]["rows"] == 5
    v("cp", "p.vcol", "q.vcol")
    v("diff", "p.vcol", "q.vcol")
    v("cp", "p.vcol", "q.vcol", code=DATA)
    v("set", "q.vcol", "name=zz", "--row", "0")
    assert v.rows("diff", "p.vcol", "q.vcol", code=NONE) == [{"row": 0, "column": "name", "first": "Ann", "second": "zz"}]
    v("mv", "q.vcol", "note", "remark")
    v("rm", "q.vcol", "-c", "remark", "-y")
    assert [c["column"] for c in v.rows("schema", "q.vcol")] == ["id", "name", "price"]
    v.write("e.csv", "extra\n1\n2\n3\n4\n5\n")
    v("paste", "q.vcol", "e.csv")
    assert v.rows("tail", "-1", "q.vcol")[0]["extra"] == 5
    v("merge", "m.vcol", "p.vcol", "p.vcol")
    assert v.rows("wc", "m.vcol")[0]["rows"] == 10
    v("split", "m.vcol", "part", "-n", "4")
    assert [r["rows"] for r in v.rows("wc", *sorted(x for x in os.listdir(v.dir) if x.startswith("part-")))] == [4, 4, 2, 10]
    v("cp", "p.vcol", "k.vcol", "--mask", "name=last1,price=null", "-c", "name,price")
    assert v.rows("cat", "k.vcol")[0] == {"name": "**n", "price": None}
    v("cp", "p.vcol", "k2.vcol", "--mask", "name=hash", code=USAGE)
    v("scope", "p.vcol", "s", "-c", "price", "-w", "id > 1")
    assert "s" in json.loads(v("scope", "p.vcol"))
    v("scope", "p.vcol", "s", "--drop")
    v("touch", "p.vcol")
    v.write("small.csv", "id,name,price,note\n5,x,1,y\n")
    v("import", "small.csv", "small.vcol")
    v("append", "p.vcol", "small.vcol")
    assert v.rows("tail", "-1", "p.vcol")[0]["id"] == 5
    os.mkdir(v.path("ds"))
    v("cp", "p.vcol", "ds/a.vcol")
    v("cp", "p.vcol", "ds/b.vcol")
    v("dataset", "ds", "add", "a.vcol", "b.vcol", "--id", "d1")
    v("dataset", "ds", "add", "a.vcol", "--id", "d1")
    v("dataset", "ds", "compact")
    assert [r["rows"] for r in v.rows("dataset", "ds")] == [12]
    v("dataset", "ds", "vacuum", "--older", "0", "-y")
    assert len([x for x in os.listdir(v.path("ds")) if x.endswith(".vcol")]) == 1
    # folders with a value in their name; files by their age
    for day in "29", "30":
        os.makedirs(v.path("log/day=2026-12-" + day))
        v("cp", "p.vcol", "log/day=2026-12-%s/a.vcol" % day)
    assert [r["values"] for r in v.rows("dataset", "log", "files")] == ["day=2026-12-29", "day=2026-12-30"]
    assert [r["path"] for r in v.rows("dataset", "log", "files", "-w", "day >= 2026-12-30")] == ["day=2026-12-30/a.vcol"]
    old = v.path("log/day=2026-12-29/a.vcol")
    os.utime(old, (1e9, 1e9))
    assert [(r["path"], r["then"]) for r in v.rows("tidy", "log", "--days", "30")] == [("day=2026-12-29/a.vcol", "tell")]
    v("tidy", "log", "--days", "30", "--move", "kept")
    assert os.path.exists(old)
    v("tidy", "log", "*.vcol", "--days", "30", "--move", "kept", "-y")
    assert os.path.exists(old)                                         # * does not go into folders
    v("tidy", "log", "--days", "30", "--move", "kept", "-y")
    assert not os.path.exists(old) and os.path.exists(v.path("kept/day=2026-12-29/a.vcol"))
    for f in os.listdir(v.path("ds")):
        if f.endswith(".vcol"):
            os.utime(v.path("ds/" + f), (1e9, 1e9))
    v("tidy", "ds", "--days", "30", "--remove", "-y", code=BUSY)
    assert v.rows("dataset", "ds")[0]["rows"] == 12
    v("tidy", "log", code=USAGE)
    v("tidy", "log", "--days", "1", "--remove", "--compact", code=USAGE)


def database(v):
    v.write("o.csv", "id,name,price\n1,Ann,9.5\n2,Bob,12.25\n3,Cy,100\n")
    v("init", "s.vcol")
    v("cat", "s.vcol", code=NOTFOUND)
    v("sql", "s.vcol", "CREATE TABLE c (id int primary key, n text not null default 'x;y')")
    assert v("cat", "s.vcol", "--csv").split() == ["id,n"] and v.rows("wc", "s.vcol")[0]["rows"] == 0 and len(v.rows("schema", "s.vcol")) == 2
    v("append", "s.vcol", data='{"id":8}\n')
    assert v.rows("cat", "s.vcol") == [{"id": 8, "n": "x;y"}]
    v("append", "s.vcol", "--key", "id", data="id,n\n8,eight\n9,nine\n")
    assert [r["n"] for r in v.rows("cat", "s.vcol")] == ["eight", "nine"]
    v("append", "s.vcol", data='{"id":8}\n', code=DATA)
    v.write("a.csv", "id,n\n10,a\n")
    v("import", "a.csv", "a.vcol")
    v("append", "s.vcol", "a.vcol")
    assert [r["id"] for r in v.rows("cat", "s.vcol")] == [8, 9, 10], "rows of a .vcol file go into the table"
    v("import", "o.csv", "s.vcol")
    v("cat", "s.vcol", code=USAGE)
    v("cat", "s.vcol", "-t", "nix", code=NOTFOUND)
    assert [r["table"] for r in v.rows("ls", "s.vcol")] == ["c", "o"]
    v("set", "s.vcol", "-t", "c", "n=zz", "-w", "id = 8")
    v("set", "s.vcol", "-t", "c", "id=9", "--row", "0", code=DATA)
    v("rm", "s.vcol", "-t", "c", "-w", "id = 9", "-y")
    assert v.rows("cat", "s.vcol", "-t", "main.c") == [{"id": 8, "n": "zz"}, {"id": 10, "n": "a"}]
    v("set", "s.vcol", "-t", "c", "n=kept", "--row", "0", "--keep")
    assert v.rows("cat", "s.vcol", "-t", "c", "--at", "1")[0]["n"] == "zz"
    v("rules", "s.vcol", "-t", "o", '{"key":["id"]}')
    assert json.loads(v("rules", "s.vcol", "-t", "o"))["key"] == ["id"]
    v("rules", "s.vcol", "-t", "o", "{", code=USAGE)
    v("note", "s.vcol", '{"views":{"v":"SELECT 1"}}')
    assert "views" in json.loads(v("note", "s.vcol"))
    v("note", "s.vcol", "--remove")
    v("note", "s.vcol", code=NONE)
    v("db", "s.vcol", "create", "zwei")
    v("db", "s.vcol", "rename", "zwei", "two")
    v("import", "o.csv", "s.vcol", "-t", "two.o2")
    assert len(v.rows("cat", "s.vcol", "-t", "o2", "--db", "two")) == 3
    v("db", "s.vcol", "detach", "two", "two.vcol")
    v("db", "s.vcol", "attach", "two.vcol", "--db", "two", "--as", "drei")
    v("db", "s.vcol", "drop", "drei", code=USAGE)
    v("db", "s.vcol", "drop", "drei", "-y")
    v("db", "s.vcol", "wal", "on")
    v("sql", "s.vcol", "INSERT INTO c VALUES (5, 'wal')")
    v("checkpoint", "s.vcol")
    v("db", "s.vcol", "wal", "off")
    v("backup", "s.vcol", "b.vcol")
    v("vacuum", "s.vcol")
    v("vacuum", "s.vcol", "small.vcol")
    v("verify", "s.vcol", "b.vcol", "small.vcol")
    v("db", "s.vcol", "to-plain", "o", "plain.vcol")
    assert len(v.rows("cat", "plain.vcol")) == 3
    v("cp", "s.vcol", "c2.vcol", "-t", "c")
    assert len(v.rows("cat", "c2.vcol")) == 3
    v("mv", "s.vcol", "o", "oo", "--rename-table")
    v("mv", "s.vcol", "-t", "oo", "name", "nm")
    v("fold", "s.vcol", "-t", "oo", "--storage", '{"layout":"chunked"}')
    v("rm", "s.vcol", "--drop", "-t", "oo", "-y")
    assert [r["table"] for r in v.rows("ls", "s.vcol")] == ["c"]
    json.loads(v("stat", "s.vcol", "--json"))
    v("sql", "s.vcol", "--tx", "INSERT INTO c VALUES (70,'t'); UPDATE c SET n = 'u' WHERE id = 70; SELECT * FROM c")
    left = [x for x in os.listdir(v.dir) if "\x1f" in x or ".read-" in x or ".stage-" in x]
    assert not left, left


def queries(v):
    v("init", "s.vcol")
    assert v("sql", "s.vcol", "CREATE TABLE c (id int primary key, n text); INSERT INTO c VALUES (1,'a;''b'),(2,$$x;y$$); -- end\nSELECT * FROM c", "--csv").splitlines() == ["id,n", "1,a;'b", "2,x;y"]
    assert v.rows("sql", "s.vcol", "SELECT id FROM c WHERE id = $1 OR n = $2", "-p", "1", "-p", "x;y") == [{"id": 1}, {"id": 2}]
    assert v.rows("sql", "s.vcol", "SELECT 1.5 AS a, true AS b, null AS c, $1 AS d", "-p", "text:42") == [{"a": 1.5, "b": True, "c": None, "d": "42"}]
    assert v.rows("sql", "s.vcol", "SELECT `id` FROM c -- hey ; ' \n WHERE n = E'a;\\'b' /* ; /* ' */ ; */") == [{"id": 1}]
    v("sql", "s.vcol", "-s", "mysql", "SELECT 1", code=USAGE)  # there is one SQL
    assert v("sql", "s.vcol", "SELECT 1 AS a$b$; SELECT $q$;$z$;$q$ AS t; SELECT 3 AS \"x;\"", "--csv").splitlines() == ["a$b$", "1", "t", ";$z$;", "x;", "3"]
    v("sql", "s.vcol", "SELECT 'open", code=USAGE)
    v("sql", "s.vcol", "SELECT /* open", code=USAGE)
    v("sql", "s.vcol", "'", code=USAGE)
    assert v("sql", "s.vcol", "SELECT 1 AS a; SELEC 2; SELECT 3 AS a", "--csv", code=USAGE).split() == ["a", "1"]
    assert v("sql", "s.vcol", "--keep-going", "SELECT 1 AS a; SELEC 2; SELECT 3 AS a", "--csv", code=USAGE).split() == ["a", "1", "a", "3"]
    v("sql", "s.vcol", "--tx", "INSERT INTO c VALUES (3,'c'); INSERT INTO c VALUES (3,'dup')", code=DATA)
    assert v.rows("wc", "s.vcol")[0]["rows"] == 2
    v.write("f.sql", b"\xef\xbb\xbfINSERT INTO c VALUES (3,'c');\r\nSELECT count(*) AS n FROM c;\r\n")
    assert v.rows("sql", "s.vcol", "-f", "f.sql") == [{"n": 3}]
    assert v.rows("sql", "s.vcol", data="SELECT count(*) AS n FROM c") == [{"n": 3}]
    v("sql", "s.vcol", "--read-only", "DELETE FROM c", code=PERM)
    v("doc", "s.vcol", "db.p.insertMany([{_id: 1, a: 'x', d: ISODate('2026-01-01T00:00:00Z'), l: NumberLong('5'), n: [1,2,]}, {_id: 2, a: 'it\\'s'}, {\"_id\": 3, a: -1.5e3}])")
    assert [d["_id"] for d in map(json.loads, v("doc", "s.vcol", "db.p.find({_id: {$gt: 1}}).sort({_id: -1}).limit(5)").splitlines())] == [3, 2]
    assert json.loads(v("doc", "s.vcol", "db.p.find({a: /^X/i})")) == {"_id": 1, "a": "x", "d": {"$date": "2026-01-01T00:00:00.000Z"}, "l": 5, "n": [1, 2]}
    assert json.loads(v("doc", "s.vcol", "{count: 'p', query: {}}"))["n"] == 3
    assert json.loads(v("doc", "s.vcol", "db.p.findOneAndUpdate({_id: 2}, {$set: {a: 'q'}}, {returnDocument: 'after'})"))["value"]["a"] == "q"
    assert json.loads(v("doc", "s.vcol", "db.p.aggregate([{$group: {_id: null, s: {$sum: '$_id'}}}])"))["s"] == 6
    v("doc", "s.vcol", "db.p.updateMany({}, {$inc: {k: 1}}); db.p.deleteOne({_id: 3}); db.p.createIndex({a: 1}, {unique: true}); show tables; use main; db['p'].renameCollection('pp')")
    assert "$numberInt" in v("doc", "s.vcol", "db.getCollection('pp').find({_id: 1}, {k: 1})", "--types")
    for bad in "db.p.foo()", "{find: 'p', filter: {", "db.p.find({a: b})", "nonsense", "db.p.deleteMany()", "db.p.find(", "[1", "{a: 'x", "db.", "{'a' 1}", "show", "use", "db.p.find({$date})", "/x", "db[", "{a:/x", "{a:+}", "{a:ISODate(}":
        v("doc", "s.vcol", bad, code=USAGE)
    assert json.loads(v("query", "s.vcol", "{count: 'pp'}"))["n"] == 2 and v.rows("query", "s.vcol", "SELECT count(*) AS n FROM c") == [{"n": 3}]
    v("key", "s.vcol", "SET", "a", "x y")
    assert v("key", "s.vcol", "GET", "a") == "x y\n" and v("key", "--grid", "s.vcol", "GET", "a") == '"x y"\n' and json.loads(v("key", "--json", "s.vcol", "MGET", "a", "no")) == ["x y", None]
    v("key", "s.vcol", "INCR", "a", code=FAIL)
    v("key", "s.vcol", "SET w 'x  y'", "--keep")
    assert v("key", "s.vcol", "GET w") == "x  y\n" and v("key", "s.vcol", "--json", "GET", "w") == '"x  y"\n'
    assert v("key", "s.vcol", data='RPUSH l 1 "2 \\x41" 3\nLRANGE l 0 -1\n') == "3\n1\n2 A\n3\n"
    v("key", "-x", "s.vcol", "SET", "b", data=b"\0\xff\n")
    assert v("key", "s.vcol", "GET", "b", raw=True) == b"\0\xff\n\n"
    v("key", "s.vcol", "SET", "--odd", "-1")
    assert v("key", "s.vcol", "GET", "--odd") == "-1\n"
    out = v("shell", "s.vcol", data="SELECT id\nFROM c\nWHERE id < 2;\n\\doc\ndb.pp.countDocuments({})\n\\key\nGET a\n\\sql\n\\d\n\\d c\n\\l\n\\use main\n\\csv\nSELECT 7 AS x;\n\\q\nSELECT 8;\n")
    assert '"n":2' in out and "x y" in out and "x\n7\n" in out and "8" not in out.split("x\n7\n")[1]
    v("shell", "s.vcol", data="SELEC;\nSELECT 1;\n", code=USAGE)
    v("cat", "s.vcol", "-t", "c", "-o", "x.txt")
    v("sql", "x.txt", "SELECT 1", code=FAIL)



def autosave(v):
    """when waiting changes are saved: the default, a file of its own, what is refused, and another name for the file"""
    def now(*a, **k):
        return dict((r["what"], r["value"]) for r in v.rows("autosave", *a, **k))

    v("init", "a.vcol")
    assert now() == {"autosave": "on", "after the last change": "1s", "every": "5s", "set for": "default"}, now()
    assert now("a.vcol") == now()
    assert now("a.vcol", "--after", "5s", "--every", "2m") == {"autosave": "on", "after the last change": "5s", "every": "2m", "set for": "this file"}
    assert now("--every", "off")["every"] == "off" and now("a.vcol")["every"] == "2m"
    assert now("a.vcol", "off")["autosave"] == "off" and now("a.vcol")["after the last change"] == "5s"
    assert now("a.vcol", "on", "--after", "90")["after the last change"] == "90s"
    v("mv", "a.vcol", "b.vcol")
    assert now("b.vcol")["set for"] == "this file" and now("b.vcol")["after the last change"] == "90s", now("b.vcol")
    assert now("b.vcol", "--after", "1500ms")["after the last change"] == "1500ms"
    v("autosave", "a.vcol", code=NOTFOUND)
    v("autosave", "b.vcol", "--after", "10ms", code=USAGE)
    assert "one second" in v.err, v.err
    v("autosave", "b.vcol", "--after", "soon", code=USAGE)
    v("autosave", "b.vcol", "off", "--after", "5s", code=USAGE)
    # they go with the file: in the Config.vcol of its folder, into copies, backups and packages
    kept = lambda: {r["name"] for r in v.rows("config")}
    assert kept() == {"b.vcol.save"} and {r["kind"] for r in v.rows("config")} == {"autosave"}, v.rows("config")
    assert sorted(os.listdir(v.dir)) == ["Config.vcol", "b.vcol"], os.listdir(v.dir)
    v("cp", "b.vcol", "c.vcol")
    v("backup", "b.vcol", "d.vcol")
    v("pkg", "b.vcol")
    v("pkg", "unpack", "b.pkg.vcol", "out")
    for f in ("c.vcol", "d.vcol", "out/b.vcol"):
        assert now(f) == now("b.vcol") and now(f)["set for"] == "this file", (f, now(f))
    assert now("c.vcol", "off")["autosave"] == "off" and now("b.vcol")["autosave"] == "on" and kept() == {"b.vcol.save", "c.vcol.save", "d.vcol.save"}
    v("config", "check")
    assert now("c.vcol", "reset")["set for"] == "default" and "c.vcol.save" not in kept()
    # a file that cannot hold them (another ending): only for this account, and that is said
    v.write("n.txt", "x")
    assert now("n.txt", "--after", "7s")["set for"] == "this file, here only" and "n.txt.save" not in kept()
    assert now("n.txt", "reset")["set for"] == "default"
    if os.name != "nt" and os.geteuid():
        os.chmod(v.path("out"), 0o555)
        assert now("out/b.vcol", "--after", "7s")["set for"] == "this file, here only" and now("out/b.vcol")["after the last change"] == "7s"
        os.chmod(v.path("out"), 0o755)
        assert now("out/b.vcol", "--after", "8s")["set for"] == "this file" and now("out/b.vcol")["after the last change"] == "8s"
    assert now("b.vcol", "reset") == {"autosave": "on", "after the last change": "1s", "every": "off", "set for": "default"} and "b.vcol.save" not in kept()
    assert now("reset")["every"] == "5s"


def unfinished(v):
    """files that a writer is working at are in no package, archive and file system"""
    os.mkdir(v.path("u"))
    v("init", "u/s.vcol")
    v("sql", "u/s.vcol", "CREATE TABLE t (a int)")
    v("sql", "u/s.vcol", "INSERT INTO t VALUES (1)")
    data = open(v.path("u/s.vcol"), "rb").read()
    for kind in ("tx", "part", "next", "stage", "piece"):
        open(v.path("u/s.vcol.%s-0123456789abcdef" % kind), "wb").write(data)
    v("pkg", "u", "-o", "all.pkg.vcol")
    assert "s.vcol" in v("pkg", "list", "all.pkg.vcol") and "0123456789abcdef" not in v("pkg", "list", "all.pkg.vcol")
    v("archive", "a.vcola", "pack", "u")
    assert "s.vcol" in v("archive", "a.vcola", "list") and "0123456789abcdef" not in v("archive", "a.vcola", "list")
    v("fs", "f.vcol", "make")
    v("fs", "f.vcol", "put", "u", "/u")
    assert "s.vcol" in v("fs", "f.vcol", "ls", "/u") and "0123456789abcdef" not in v("fs", "f.vcol", "ls", "/u")


def history(v):
    """what was done to a file: off until it is switched on, limits, filters"""
    v.write("p.csv", "id,name\n1,Ann\n2,Bo\n3,Cy\n")
    v("init", "h.vcol")
    v("sql", "h.vcol", "CREATE TABLE p (id int, name text)")
    v("sql", "h.vcol", "INSERT INTO p VALUES (1, 'Ann'), (2, 'Bo'), (3, 'Cy')")
    assert not v.exists("h.vcol.hist")
    v("history", "h.vcol", code=NOTFOUND)
    assert "vcol history h.vcol on" in v.err, v.err
    v("history", "gone.vcol", "state", code=NOTFOUND)
    state = dict((r["what"], r["value"]) for r in v.rows("history", "h.vcol", "on", "--most", "300"))
    assert state["on"] == "true" and state["index_bytes"] == "2" and state["held"] == "1", state
    v("sql", "h.vcol", "UPDATE p SET name = 'Di' WHERE id = 2")
    v("sql", "h.vcol", "DELETE FROM p WHERE id = 1")
    got = v.rows("history", "h.vcol", "--kind", "update")
    assert len(got) == 1 and (got[0]["table"], got[0]["rows"], got[0]["columns"], got[0]["how"]) == ("p", "1", "name", "SQL UPDATE"), got
    assert v.rows("history", "h.vcol", "-t", "p", "--limit", "1")[0]["how"] == "clean-up"
    v("history", "h.vcol", "off")
    n = len(v.rows("history", "h.vcol"))
    v("sql", "h.vcol", "INSERT INTO p VALUES (4, 'Ed')")
    assert len(v.rows("history", "h.vcol")) == n
    v("history", "h.vcol", "on", "--most", "2")
    got = v.rows("history", "h.vcol")
    assert len(got) == 2 and not got[0]["who"], got
    v("history", "h.vcol", "--kind", "nonsense", code=USAGE)
    v("mv", "h.vcol", "i.vcol")
    assert v.exists("i.vcol") and [r["name"] for r in v.rows("config")] == ["i.vcol.hist"] and not v.exists("h.vcol")
    v("cp", "i.vcol", "j.vcol")
    v("mv", "i.vcol", "j.vcol", code=DATA)
    v("mv", "i.vcol", "h.vcol")
    v("history", "h.vcol", "on", "--most", "2")
    v("history", "h.vcol", "sideways", code=USAGE)
    v("sql", "h.vcol.hist", "DELETE FROM files", code=(PERM, DATA, USAGE, FAIL))
    assert int(v.rows("sql", "h.vcol.hist", "SELECT count(*) AS n FROM files")[0]["n"]) == 2


def beside(v):
    """which file it is, what was done with it, what people say about it"""
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE p (id int, name text)")
    of = lambda f: dict((r["what"], r["value"]) for r in v.rows("id", f))
    first = of("s.vcol")
    assert len(first["uid"]) == 128 and first["kind"] == "data", first
    shutil.copyfile(v.path("s.vcol"), v.path("t.vcol"))
    assert of("t.vcol")["uid"] == first["uid"]
    v("id", "new", "t.vcol")
    assert of("t.vcol")["uid"] != first["uid"] == of("s.vcol")["uid"]
    v("id", "old", "t.vcol", code=USAGE)
    v("id", "gone.vcol", code=NOTFOUND)
    v("filelog", "s.vcol", code=NOTFOUND)
    assert "vcol filelog s.vcol on" in v.err, v.err
    v("filelog", "s.vcol", "on")
    v("sql", "s.vcol", "INSERT INTO p VALUES (1, 'very private')")
    v("sql", "s.vcol", "INSERT INTO unknown_table VALUES (1)", code=(USAGE, FAIL, NOTFOUND, DATA))
    text = v("filelog", "s.vcol", "--json")
    assert "command" in text and "refused" in text and "private" not in text and "unknown_table" not in text, text
    n = len(v.rows("filelog", "s.vcol"))
    assert n >= 1 and len(v.rows("filelog", "s.vcol", "--limit", "1")) == 1
    v("filelog", "s.vcol", "sing", code=USAGE)
    v("filelog", "s.vcol", "discard", code=USAGE)
    v("filelog", "s.vcol", "discard", "--yes")
    v("filelog", "s.vcol", code=NOTFOUND)
    os.mkdir(v.path("in"))
    v.write("in/plan.txt", "do it")
    v("archive", "b.vcol", "pack", "in")
    v("describe", "b.vcol", "set", "entry", "plan.txt", '{"title":"The plan"}')
    v("describe", "b.vcol", "set", "entry", "plan.txt", '{"title":"The plan, again"}')
    v("describe", "b.vcol", "set", "entry", "gone.txt", "{}")
    assert [(r["number"], r["name"]) for r in v.rows("describe", "b.vcol")] == [(1, "plan.txt"), (2, "gone.txt")]
    assert "again" in v("describe", "b.vcol", "get", "1")
    assert [r["name"] for r in v.rows("describe", "b.vcol", "--check", code=NONE)] == ["gone.txt"]
    v("describe", "b.vcol", "drop", "2")
    v("describe", "b.vcol", "--check")
    v("describe", "b.vcol", "set", "entry", "x", "no json", code=USAGE)
    v("describe", "b.vcol", "set", "song", "x", "{}", code=USAGE)
    v("mv", "b.vcol", "c.vcol")
    assert "again" in v("describe", "c.vcol", "get", "1")


def pages(v):
    """summaries, inputs, sheets and pages beside a file: listed, checked, and along with copies, moves, backups and replicas"""
    def ask(f, code=OK, **command):
        v.write("ask", json.dumps({"op": "dataset", "path": f, "command": command}))
        return json.loads(v("work", "ask", code=code)).get("result")
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE sales (id int, price int)")
    v("sql", "s.vcol", "INSERT INTO sales VALUES (1, 5), (2, 7)")
    assert v("pages", "s.vcol") == "number\tkind\tname\ttable\n" and not v.exists("s.dvcol")
    ask("s.vcol", do="save", revision=0, objects=[{"number": 0, "kind": "summary", "name": "revenue", "text": {"table": "sales", "formula": "=SUM([price])"}},
        {"number": 0, "kind": "table", "name": "sales", "text": {"columns": []}}])
    assert v("pages", "s.vcol") == "number\tkind\tname\ttable\n1\tsummary\trevenue\tsales\n2\ttable\tsales\tsales\n" == v("pages", "s.dvcol")
    v("pages", "s.vcol", "--check")
    v("cp", "s.vcol", "t.vcol"); v("backup", "s.vcol", "u.vcol"); v("mv", "u.vcol", "w.vcol")
    assert v("pages", "t.vcol") == v("pages", "w.vcol") == v("pages", "s.vcol") and not v.exists("u.dvcol")
    v("sql", "s.vcol", "ALTER TABLE sales RENAME COLUMN price TO cost")
    got = v.rows("pages", "s.vcol", "--check", code=NONE)
    assert any("no column" in r["why"] or "price" in r["why"] for r in got) and any("perhaps it is called 'cost' now" in r["why"] for r in got), got
    assert [x["name"] for x in ask("s.vcol", do="rename", revision=1, table="sales", column="price", to="cost")["changed"]] == ["revenue", "sales"]
    assert v("pages", "s.vcol", "--check") == "number\tkind\tname\twhy\n" and ask("s.vcol", do="get", number=1)["text"]["formula"] == "=SUM([cost])"
    ask("s.vcol", do="drop", revision=1, numbers=[1], code=BUSY)
    v.write("s.dvcol", "no such thing")
    v("pages", "s.vcol", code=BUSY)  # one beside the data and one in Config.vcol
    v("config", "drop", "s.dvcol", "--yes", code=PERM)  # it belongs to its data
    os.unlink(v.path("Config.vcol"))
    v("pages", "s.vcol", code=CORRUPT)
    assert len(v.rows("cat", "s.vcol", "-t", "sales")) == 2                    # the data does not mind


def config(v):
    """what belongs to the data lies in one Config.vcol: listed, checked, taken out and in; an older folder is read as it is"""
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE t (id int, n int)")
    v("history", "s.vcol", "on")
    v("sql", "s.vcol", "CREATE FUNCTION twice(a int) RETURNS int BEGIN RETURN a * 2; END")
    v("sql", "s.vcol", "INSERT INTO t VALUES (1, 5), (2, 7)")
    assert sorted(os.listdir(v.dir)) == ["Config.vcol", "s.vcol"], os.listdir(v.dir)
    assert {r["name"] for r in v.rows("config")} == {"s.qvcol", "s.vcol.hist"}
    v("config", "check")
    v("config", "out", "s.qvcol", "copy.qvcol")
    v("config", "out", "s.qvcol", "copy.qvcol", code=DATA)
    was = open(v.path("copy.qvcol"), "rb").read()
    v("config", "drop", "s.qvcol", code=USAGE)
    v("config", "drop", "s.qvcol", "--yes", code=PERM)  # it belongs to its data
    v("config", "rename", "s.qvcol", "aside.qvcol")
    v("config", "drop", "aside.qvcol", "--yes")
    v("query", "s.vcol", "SELECT twice(n) FROM t", code=(NOTFOUND, USAGE, DATA, FAIL))
    v.write("s.qvcol", was)
    assert v("query", "s.vcol", "SELECT twice(n) AS n FROM t") == "n\n10\n14\n"  # beside the data, and approved as before: the same bytes
    v("config", "take", "s.qvcol")
    assert not v.exists("s.qvcol") and v("query", "s.vcol", "SELECT twice(n) AS n FROM t") == "n\n10\n14\n"
    v.write("s.qvcol", was[:-1] + bytes([was[-1] ^ 1]))
    v("config", "take", "s.qvcol", code=(BUSY, DATA))
    os.unlink(v.path("s.qvcol"))
    v("mv", "s.vcol", "r.vcol")
    assert {r["name"] for r in v.rows("config")} == {"r.qvcol", "r.vcol.hist"} and len(v.rows("history", "r.vcol")) > 2
    v("config", "tidy")
    with open(v.path("Config.vcol"), "r+b") as f:
        f.seek(4096); f.write(b"x" * 8192)
    assert len(v.rows("cat", "r.vcol", "-t", "t")) == 2  # refused: the data may be read, and not changed
    v("sql", "r.vcol", "INSERT INTO t VALUES (3, 1)", code=PERM)
    v("config", "check", code=CORRUPT)


def packages(v):
    """data with all that belongs to them as one file, its parts, and what is read in place"""
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE orders (id int PRIMARY KEY, total int)")
    v("sql", "s.vcol", "INSERT INTO orders SELECT x, x * 3 FROM generate_series(1, 300) AS g(x)")
    v("sql", "s.vcol", "CREATE FUNCTION twice(a int) RETURNS int BEGIN RETURN a * 2; END")
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol")
    v.write("app.log", "a line\n")
    v("pkg", "s.vcol", "--log", "app.log")
    assert "logs" in v.err and "procedures" in v.err, v.err
    v("pkg", "s.vcol", code=DATA)  # it is there already
    assert {r["name"] for r in v.rows("pkg", "list", "s.pkg.vcol")} >= {"s.vcol", "Config.vcol", "logs/app.log", "state.json"}
    v("pkg", "check", "s.pkg.vcol")
    assert v("cat", "s.pkg.vcol", "-t", "orders") == v("cat", "s.vcol", "-t", "orders")
    v("sql", "s.pkg.vcol", "DELETE FROM orders", code=(PERM, FAIL))
    v("pkg", "unpack", "s.pkg.vcol", "out")
    assert "approved" in v.err and v("cat", "out/s.vcol", "-t", "orders") == v("cat", "s.vcol", "-t", "orders") and v.exists("out/s.logs/app.log")
    v("pkg", "unpack", "s.pkg.vcol", "out", code=DATA)
    v("pkg", "p.vcol", "s.vcol", "-o", "two.pkg.vcol")
    v("cat", "two.pkg.vcol", code=FAIL)
    assert "several files" in v.err
    assert v("cat", "two.pkg.vcol::p.vcol") == v("cat", "p.vcol") and "several files" not in v.err
    assert v("cat", "two.pkg.vcol::s.vcol::orders") == v("cat", "s.vcol", "-t", "orders")
    v("pkg", "unpack", "two.pkg.vcol", "o2")
    v.write("noise.csv", "n\n" + "\n".join(hashlib.sha256(b"%d" % k).hexdigest()[:9] for k in range(60000)))
    v("import", "noise.csv", "noise.vcol")
    v("pkg", "noise.vcol", "s.vcol", "-o", "big.pkg.vcol", "--part", "64K")
    parts = sorted(n for n in os.listdir(v.dir) if n.startswith("big-"))
    assert len(parts) > 2 and not v.exists("big.pkg.vcol"), parts
    first = "big-1-of-%d.pkg.vcol" % len(parts)
    v("pkg", "check", first)
    assert v("cat", first + "::noise.vcol") == v("cat", "noise.vcol")
    v("pkg", "join", first, "big.pkg.vcol")
    v("pkg", "check", "big.pkg.vcol")
    os.rename(v.path("big-2-of-%d.pkg.vcol" % len(parts)), v.path("big-2.pkg (1).vcol"))
    v("pkg", "check", first)  # found by what they are, not by name
    os.unlink(v.path("big-2.pkg (1).vcol"))
    v("pkg", "check", first, code=(NOTFOUND, CORRUPT))
    v("import", "p.csv", "x.pkg.vcol", code=USAGE)
    v("import", "p.csv", "Config.vcol", code=(USAGE, DATA))
    # a table in many files: all of them, by the name of its lookup file, which lies in Config.vcol
    v("cp", "p.vcol", "copy.vcol")
    v("partitions", "pack", "set.ptn.lku", "t=copy.vcol")
    v("pkg", "set.ptn.lku")
    v("pkg", "check", "set.pkg.vcol")
    v("pkg", "unpack", "set.pkg.vcol", "o4")
    assert v("partitions", "read", "o4/set.ptn.lku", "t") == v("partitions", "read", "set.ptn.lku", "t") != ""
    # versions and branches: the files of NAME.versions/ and the list of them in Config.vcol
    v("import", "p.csv", "f.vcol")
    v("ver", "f.vcol", "init")
    v("ver", "f.vcol", "branch", "dev")
    v("set", "f.vcol@dev", "price=1.5", "-w", "id = 2")
    v("ver", "f.vcol", "commit", "dev", "-m", "another price")
    old, dev, log = v("cat", "f.vcol@main"), v("cat", "f.vcol@dev"), v("ver", "f.vcol", "log", "dev")
    assert old != dev
    v("pkg", "f.vcol")
    assert "older states" in v.err, v.err
    v("pkg", "check", "f.pkg.vcol")
    v("pkg", "unpack", "f.pkg.vcol", "o5")
    assert v("cat", "o5/f.vcol@main") == old and v("cat", "o5/f.vcol@dev") == dev and v("ver", "o5/f.vcol", "log", "dev") == log
    v("ver", "o5/f.vcol", "verify")
    # the audit trail goes along whole, without an event that is half written; its chain can still be checked, and what it says about other files is counted
    trail = {"VCOL_AUDIT": v.path("trail.jsonl")}
    for f in ("w.vcol", "other.vcol"):
        v("init", f, env=trail)
        v("sql", f, "CREATE TABLE c (id int); INSERT INTO c VALUES (1)", env=trail)
    whole = open(v.path("trail.jsonl"), "rb").read()
    v.write("trail.jsonl", whole + b'{"half')
    v("pkg", "w.vcol", "--log", "trail.jsonl")
    assert "not about these data" in v.err, v.err
    v("pkg", "check", "w.pkg.vcol")
    v("pkg", "unpack", "w.pkg.vcol", "o3")
    assert open(v.path("o3/w.logs/audit.jsonl"), "rb").read() == whole
    v("audit", "verify", "o3/w.logs/audit.jsonl")
    assert not [n for n in os.listdir(v.path("o3")) if n not in ("w.vcol", "w.logs", "Config.vcol")], os.listdir(v.path("o3"))


def nested(v):
    """a Vcol file in an archive, and in that file: read where it is, changed as a whole"""
    os.makedirs(v.path("d/2026"))
    v("init", "d/2026/sales.vcol")
    v("sql", "d/2026/sales.vcol", "CREATE TABLE orders (id int PRIMARY KEY, total int)")
    v("sql", "d/2026/sales.vcol", "INSERT INTO orders VALUES (7, 1), (8, 2)")
    v.write("p.csv", CSV)
    v("import", "p.csv", "d/p.vcol")
    v("archive", "b.vcol", "pack", "d")
    at = "b.vcol::2026/sales.vcol"
    assert v("cat", at + "::orders") == "id\ttotal\n7\t1\n8\t2\n" and v("cat", "b.vcol::p.vcol") == v("cat", "d/p.vcol")
    assert v("query", at, "SELECT sum(total) AS s FROM orders") == "s\n3\n"
    v("query", at, "DELETE FROM orders", code=(PERM, USAGE, DATA, FAIL))
    assert v("query", at, "SELECT count(*) AS n FROM orders") == "n\n2\n"
    v("sql", at, "DELETE FROM orders", code=PERM)
    assert "vcol edit" in v.err
    v("edit", at, "set", "-t", "orders", "total=5", "-w", "id = 7")
    assert v("cat", at + "::orders") == "id\ttotal\n7\t5\n8\t2\n"
    v("edit", at, "sql", "{}", "INSERT INTO orders VALUES (9, 9)")
    assert v("query", at, "SELECT count(*) AS n FROM orders") == "n\n3\n"
    v("edit", at, "sql", "{}", "INSERT INTO nowhere VALUES (9, 9)", code=NOTFOUND)
    v("edit", at, "cat", code=USAGE)
    v("verify", "b.vcol", "--deep")
    v("cat", "b.vcol::2025/none.vcol", code=NOTFOUND)
    assert os.listdir(v.dir) and not [n for n in os.listdir(v.dir) if "\x1e" in n]


def texts(v):
    """commands that are written and run in the .qvcol itself: they stay there, marked as done"""
    v.write("setup.sql", "-- a shop\nCREATE TABLE people (id int PRIMARY KEY, name text);\nINSERT INTO people VALUES (1, 'Ann'), (2, 'Bo');\nKEY set colour 'dark red';\nCREATE USER kim PASSWORD 'long enough';\nSELECT * FROM people;\nINSERT INTO people VALUES (1, 'again');\n")
    v("run", "shop.sql", code=(USAGE, DATA, NOTFOUND, FAIL))
    out = v("write", "shop.qvcol", "-f", "setup.sql", "--run", "--json", code=(USAGE, DATA))
    assert '"name":"Bo"' in out.replace(" ", "") and "line 7" in v.err and "1 command waiting" in v.err and v.exists("shop.vcol"), v.err
    states = [(r["number"], r["state"]) for r in v.rows("text", "shop.qvcol", "--state")]
    assert states == [(1, "done"), (2, "done"), (3, "done"), (4, "done"), (5, "always"), (6, "waiting")], states
    v.write("setup.sql", v("text", "shop.qvcol").replace("(1, 'again')", "(3, 'Cy')"))
    v("write", "shop.qvcol", "-f", "setup.sql")
    v("run", "shop.qvcol")
    assert "4 commands done before" in v.err and v.rows("query", "shop.qvcol", "SELECT count(*) AS n FROM people") == [{"n": 3}], v.err
    v("run", "shop.qvcol", "--again", "6", code=(USAGE, DATA))         # Cy is there already
    v("run", "shop.qvcol", "--again", "3")
    v("write", "shop.qvcol", "KEY incr seen", "--add", "--name", "other")
    v("run", "shop.qvcol", "--name", "other")
    v("run", "shop.qvcol", "--name", "other")
    v("run", "shop.qvcol", "--name", "other", "--again", "1")
    assert v("query", "shop.vcol", "KEY get seen", "--csv").split()[-1] == "2"
    assert [(r["name"], r["done"], r["waiting"]) for r in v.rows("text", "shop.qvcol", "--list")] == [("main", 5, 0), ("other", 1, 0)]
    v("text", "shop.qvcol", "--clear")
    assert v("text", "shop.qvcol").split() == ["SELECT", "*", "FROM", "people;"]
    v("text", "shop.qvcol", "--name", "other", "--drop")
    v("text", "shop.qvcol", "--name", "other", code=NOTFOUND)
    v("text", "shop.qvcol", "--clear", "--list", code=USAGE)


def alone(v):
    """vcol-query: the same commands without the rest of vcol"""
    q = os.path.join(os.path.dirname(VCOL), "vcol-query" + (".exe" if WINDOWS else ""))
    if not os.path.exists(q):
        print("   (vcol-query is not there)")
        return

    def run(*args, code=OK, data=""):
        r = subprocess.run([*WRAP, q, *args], cwd=v.dir, input=data.encode(), capture_output=True, timeout=600)
        assert r.returncode == code, "vcol-query %s: ended with %d, not %d\n%s%s" % (args, r.returncode, code, r.stdout.decode(), r.stderr.decode())
        run.err = r.stderr.decode()
        return r.stdout.decode()

    v("init", "s.vcol")
    run("sql", "s.vcol", "CREATE TABLE c (id int primary key, n text); INSERT INTO c VALUES (1,'a'),(2,'b')")
    assert run("s.vcol", "SELECT * FROM c ORDER BY id DESC", "--csv") == "id,n\n2,b\n1,a\n" == run("s.vcol", "--csv", data="SELECT * FROM c ORDER BY id DESC")
    assert run("s.vcol", "db.d.insertOne({_id: 1})") and json.loads(run("s.vcol", "db.d.find()")) == {"_id": 1}
    run("key", "s.vcol", "SET", "a", "x y")
    assert run("key", "s.vcol", "GET a") == "x y\n" == run("key", "s.vcol", "GET", "a") == v("key", "s.vcol", "GET", "a")
    assert run("shell", "s.vcol", data="\\csv\nSELECT 1 AS a;\n\\key\nGET a\n\\d c\n").startswith("a\n1\n")
    assert "vcol-query sql" in run("help", "sql") and "vcol-query sql" in run("sql", "--help") and "shell" in run("help") and run("--version").startswith("vcol-query ")
    run("sql", "s.vcol", "SELECT 1 AS a", "-o", "out.csv", "--csv")
    assert open(v.path("out.csv")).read() == "a\n1\n"
    run("sql", "s.vcol", "SELEC nix", "-o", "no.csv", code=USAGE)
    assert not v.exists("no.csv")
    run(code=USAGE)
    run("sql", code=USAGE)
    run("sql", "s.vcol", "SELECT 1", "--seal-key", "x", code=USAGE)
    run("missing.vcol", "SELECT 1", code=NOTFOUND)
    assert run.err.startswith("vcol-query query: ")
    run("key", "s.vcol", "--keep-days", "3", "--keep", "SET a 1", code=USAGE)
    run("--nix", code=USAGE)


def convert(v):
    v.write("p.csv", CSV)
    v("import", "p.csv", "s.vcol", "-t", "main.people")
    want = v.rows("cat", "s.vcol")
    for to in "csv", "jsonl", "vcol":
        v("export", "s.vcol", "x." + to)
        v("export", "s.vcol", "x." + to, code=DATA)
        v("export", "s.vcol", "x." + to, "--force")
        if to != "vcol":
            v("import", "x." + to, "y_%s.vcol" % to)
            assert v.rows("cat", "y_%s.vcol" % to) == want, to
    assert v("export", "s.vcol", "-w", "id = 1", "-c", "id,name").splitlines() == ["id,name", "1,Ann"]
    v("import", "p.csv", "t.tsv.vcol", "--from", "xml", code=USAGE)
    for kind in "postgres", "mysql", "sqlite", "mongo", "redis":
        v("export", "s.vcol", "d." + kind, "--to", kind)
        if kind != "redis":
            v("import", "d." + kind, "i_%s.vcol" % kind)
            assert len(v.rows("cat", "i_%s.vcol" % kind)) == 4, kind


def spreadsheet(v):
    """Files of Excel there and back, and what a frontend like a spreadsheet asks for."""
    v.write("s.csv", "id,region,amount,day\n1,North,10.5,2026-01-05\n2,South,7,2026-01-06\n3,North,,2026-01-07\n")
    v("import", "s.csv", "s.vcol")
    v("export", "s.vcol", "s.xlsx")
    v("export", "s.vcol", "s.xlsx", code=DATA)
    v("import", "s.xlsx", "s2.vcol")
    assert v.rows("cat", "s2.vcol") == v.rows("cat", "s.vcol")
    v("import", "s.xlsx", "shop.vcol", "-t", "sales")
    v("query", "shop.vcol", """CREATE SHEET late ON sales AS '{"parameters": {"rate": 0.5}, "steps": [{"do": "formula", "name": "part", "formula": "=[amount]*rate"}, {"do": "select", "columns": ["part"]}]}'""")
    assert json.loads(v("blocks", "shop.vcol", '{"sheet": "late", "count": 2}'))["rows"] == [[5.25], [3.5]]
    assert json.loads(v("blocks", "shop.vcol", '{"do": "seek", "sheet": "late", "change": "rate", "of": {"column": "part"}, "goal": 35}'))["value"] == 2
    v("blocks", "shop.vcol", '{"sheet": "Late"}', code=NOTFOUND)
    v("append", "shop.vcol", "s.xlsx", "-t", "sales", "--sheet", "1")
    said = json.loads(v("export", "shop.vcol", "late.xlsx", "--sheet", "late"))
    assert (said["rows"], said["columns"]) == (6, 1), said
    v("export", "shop.vcol", "part.xlsx", "-t", "sales", "-w", "id = 2", "-c", "id,region")
    v("import", "part.xlsx", "part.vcol")
    assert v.rows("cat", "part.vcol") == [{"id": 2, "region": "South"}] * 2
    v("import", "s.csv", "shop.vcol", "-t", "more")
    v("export", "shop.vcol", "shop.xlsx")
    v("import", "shop.xlsx", "all.vcol", "--sheet", "*")
    assert v.rows("cat", "all.vcol", "-t", "more")[1]["region"] == "South"
    v("import", "s.csv", "bad.vcol", "--sheet", "1", code=USAGE)
    v("import", "s.csv", "s3.vcol")
    ask = {"do": "run", "steps": [{"do": "formula", "name": "tax", "formula": "=ROUND([amount]*0.2,2)"}, {"do": "group", "by": ["region"], "values": [{"do": "sum", "column": "tax", "name": "tax"}]}, {"do": "sort", "by": [{"column": "region"}]}]}
    assert json.loads(v("blocks", "s.vcol", "-f", "-", data=json.dumps(ask)))["rows"] == [["North", 2.1], ["South", 1.4]]
    assert len(json.loads(v("blocks", "-f", "-", data='{"do":"catalog"}'))["functions"]) > 600


def looks(v):
    """Conditional formats in a file of Excel: its own rules where it can work them out, marked cells where it cannot."""
    v.write("l.csv", "id,price,name,day\n1,150,Apple,2026-01-05\n2,50,pie,2026-02-06\n3,,\"a \"\"b\"\" <c>\",\n4,200,apple pie,2027-01-01\n")
    v("import", "l.csv", "l.vcol")
    formats = [
        {"columns": ["price"], "where": {"column": "price", "is": "greater", "value": 100}, "style": {"fill": "#ff0000", "color": "#fff", "bold": True}, "stop": True},
        {"where": {"column": "name", "is": "contains", "value": "a \"b\" <"}}, {"where": "=[id]*2>4"}, {"columns": ["day"], "where": {"column": "day", "is": "at_most", "value": "2026-02-06"}},
        {"columns": ["price"], "where": {"column": "price", "is": "top", "count": 1}}, {"columns": ["id", "name"], "where": {"column": "name", "is": "regex", "value": "^a"}, "style": {"border": 1}},
        {"kind": "scale", "columns": ["price"], "style": {"colors": ["#FFFFFF", "#00FF00"]}}, {"kind": "bar", "column": "id"}, {"kind": "icons", "column": "price", "style": {"set": "5Rating"}}, {"off": True}]
    v.write("l.json", json.dumps(formats))
    said = json.loads(v("export", "l.vcol", "l.xlsx", "--formats", "l.json"))
    assert [f["live"] for f in said["formats"]] == [True] * 5 + [False] + [True] * 3 and [f.get("unknown") for f in said["formats"]] == [None] * 5 + ["border"] + [None] * 3, said
    with zipfile.ZipFile(v.path("l.xlsx")) as z:
        sheet, styles = z.read("xl/worksheets/sheet1.xml").decode(), z.read("xl/styles.xml").decode()
    for want in ("<conditionalFormatting sqref=\"B2:B5\"><cfRule type=\"expression\" priority=\"1\" dxfId=\"0\" stopIfTrue=\"1\"><formula>AND(ISNUMBER($B2),$B2&gt;100)</formula></cfRule></conditionalFormatting>",
                 "<conditionalFormatting sqref=\"A2:D5\"><cfRule type=\"expression\" priority=\"2\" dxfId=\"1\"><formula>ISNUMBER(SEARCH(&quot;a &quot;&quot;b&quot;&quot; &lt;&quot;,$C2))</formula>", "<formula>(($A2*2)&gt;4)</formula>",
                 "<formula>AND(ISNUMBER($D2),$D2&lt;DATE(2026,2,6)+1)</formula>", "<cfRule type=\"top10\" priority=\"5\" dxfId=\"4\" rank=\"1\"/>", "sqref=\"A2 C2 A4:A5 C4:C5\"><cfRule type=\"expression\" priority=\"6\" dxfId=\"5\"><formula>TRUE</formula>",
                 "<colorScale><cfvo type=\"min\"/><cfvo type=\"max\"/><color rgb=\"FFFFFFFF\"/><color rgb=\"FF00FF00\"/></colorScale>", "<dataBar>", "<iconSet iconSet=\"5Rating\">"):
        assert want in sheet, (want, sheet[sheet.index("</sheetData>"):])
    assert sheet.index("<autoFilter") < sheet.index("<conditionalFormatting") and "<dxfs count=\"6\"><dxf><font><b/><color rgb=\"FFFFFFFF\"/></font><fill>" in styles
    v("export", "l.vcol", "l.xlsx", "--formats", "l.json", code=DATA)
    v("import", "l.xlsx", "l2.vcol")
    assert v.rows("cat", "l2.vcol") == v.rows("cat", "l.vcol")
    v("export", "l.vcol", "l.csv", "--formats", "l.json", "--force", code=USAGE)
    v("export", "l.vcol", "n.xlsx", "--formats", "l.csv", code=USAGE)
    said = json.loads(v("export", "l.vcol", "l.xlsx", "--formats", "-", "--force", "-c", "id,name", "-n", "2", data='{"formats": [{"where": "=[id]>1"}]}'))
    assert (said["rows"], said["columns"], said["formats"][0]["live"]) == (2, 2, True), said


def packed(v):
    """Files with several tables as one file of a partition set."""
    v.write("p.csv", "id,name\n1,ann\n2,bob\n")
    v.write("q.csv", "id,total\n1,5.5\n")
    v("import", "p.csv", "p.vcol")
    v("import", "q.csv", "q.vcol")
    v("pack", "pq.vcol", "p.vcol", "q.vcol")
    said = json.loads(v("partitions", "pack", "set.ptn.lku", "pq.vcol", "more=q.vcol"))
    assert said == {"tables": [{"name": "p", "id": 0, "rows": 2}, {"name": "q", "id": 1, "rows": 1}, {"name": "more", "id": 2, "rows": 1}]}, said
    v("partitions", "append", "set.ptn.lku", "q", "q.csv")
    v("partitions", "pack", "set.ptn.lku", "p.vcol", code=DATA)
    v("partitions", "pack", "set.ptn.lku", code=USAGE)
    one = [f for f in os.listdir(v.dir) if f.startswith("set-tables") and f.endswith(".vcol")][0]
    v("import", "p.csv", one, "-t", "new", code=FAIL)
    v("rm", one, "--drop", "-t", "p", "--yes", code=FAIL)
    v("mv", one, "p", "z", "--rename-table", code=FAIL)
    assert not v.exists("set.ptn.lku")
    v("config", "drop", "set.ptn.lku", "--yes", code=PERM)
    os.unlink(v.path("Config.vcol"))
    v("partitions", "rebuild", "set.ptn.lku")
    said = json.loads(v("partitions", "list", "set.ptn.lku"))
    assert [(t["name"], t["rows"]) for t in said["tables"]] == [("p", 2), ("q", 2), ("more", 1)] and len(said["files"]) == 1 and not said["warnings"], said
    assert v("partitions", "read", "set.ptn.lku", "p") == "row_id\tid\tname\n0\t1\tann\n1\t2\tbob\n"


def several(v):
    """several tables in one plain file"""
    v.write("people.csv", "id,name\n1,ann\n2,bob\n")
    v.write("orders.csv", "id,total\n1,5.5\n1,2.25\n2,7\n")
    v("import", "people.csv", "people.vcol")
    v("import", "orders.csv", "orders.vcol")
    v("pack", "all.vcol", "people.vcol", "sales=orders.vcol")
    assert v("tables", "all.vcol") == "name\tid\trows\npeople\t0\t2\nsales\t1\t3\n"
    v("pack", "all.vcol", "people.vcol", code=DATA)
    v("cat", "all.vcol", code=USAGE)
    assert "people, sales" in v.err
    v("cat", "all.vcol", "-t", "People", code=NOTFOUND)
    assert v("cat", "all.vcol", "-t", "main.people") == "id\tname\n1\tann\n2\tbob\n"
    v("append", "all.vcol", "people.csv", "-t", "people")
    v("set", "all.vcol", "name=zed", "--row", "0", "-t", "people", "--yes")
    v("rm", "all.vcol", "--row", "1", "-t", "people", "--yes")
    assert v("cat", "all.vcol", "-t", "people") == "id\tname\n1\tzed\n1\tann\n2\tbob\n"
    v("import", "orders.csv", "all.vcol", "-t", "third")
    v("import", "orders.csv", "all.vcol", "-t", "third", code=DATA)
    v("mv", "all.vcol", "third", "People", "--rename-table")
    v("mv", "all.vcol", "total", "sum", "-t", "People")
    assert v("cat", "all.vcol", "-t", "People").startswith("id\tsum\n")
    v("verify", "all.vcol")
    v("verify", "all.vcol", "-t", "sales")
    v("verify", "all.vcol", "-t", "none", code=NOTFOUND)
    v("unpack", "all.vcol", "out")
    v("unpack", "all.vcol", "out", code=DATA)
    assert sorted(os.listdir(v.path("out"))) == ["People-2.vcol", "people.vcol", "sales.vcol"]
    v("rm", "all.vcol", "--drop", "-t", "People", "--yes")
    v("fold", "all.vcol")
    v("export", "all.vcol", "book.xlsx")
    v("import", "book.xlsx", "back.vcol", "--sheet", "*", "--plain")
    assert v("tables", "back.vcol") == v("tables", "all.vcol") and v("cat", "back.vcol", "-t", "sales") == v("cat", "all.vcol", "-t", "sales")
    v("import", "people.csv", "orders.vcol", "-t", "more")
    assert v("tables", "orders.vcol") == "name\tid\trows\norders\t0\t3\nmore\t1\t2\n"
    v("rm", "all.vcol", "--all", "-t", "sales", "--yes")
    v("export", "all.vcol", "all.sql", "--to", "postgres")
    v("init", "all.vcol")
    v("pack", "again.vcol", "all.vcol", "orders.vcol")
    assert v("tables", "again.vcol") == "name\tid\trows\npeople\t0\t3\nsales\t1\t0\norders\t2\t3\nmore\t3\t2\n"
    v("verify", "again.vcol")


def options(v):
    """an option works, or it is an error: no command may pass over one"""
    v.write("p.csv", "id,name,price\n1,Ann,9.5\n2,Bob-secret,12.25\n3,Cy-secret,100\n")
    v("import", "p.csv", "p.vcol")
    v("cp", "p.vcol", "safe.vcol", "--safe")
    for n in "good", "wrong":
        v("keygen", n)
    v("keygen", "--secret", "s")
    v("keygen", "--secret", "t")
    v("sign", "safe.vcol", "--inside", "--key", "good.key")
    v("seal", "p.vcol", "p.sealed", "--secret-file", "s.secret")
    want = v.rows("cat", "p.vcol")
    trust, wrong = ("--untrusted", "--key", "good.pub"), ("--untrusted", "--key", "wrong.pub")
    makes = [(["cp", "safe.vcol", "o.vcol"], "o.vcol"), (["merge", "o.vcol", "safe.vcol", "safe.vcol"], "o.vcol")] + [(["export", "safe.vcol", "o." + t, "--to", t], "o." + t) for t in ("csv", "jsonl", "vcol", "postgres", "mysql", "sqlite", "redis", "mongo")]
    for args, out in makes:  # 1. what checks a file from others does so everywhere
        r = subprocess.run([*WRAP, VCOL, *args, *wrong], cwd=v.dir, capture_output=True)
        assert r.returncode not in (OK, USAGE) and not os.path.exists(v.path(out)), (args, r.returncode, r.stderr)
        v(*args, "--key", "good.pub", code=USAGE)
        v(*args, *trust, "--at", "1", code=USAGE)
        v(*args, *trust)
        assert os.path.exists(v.path(out)), args
        if out == "o.vcol":
            assert v.rows("cat", out)[:3] == want
        shutil.rmtree(v.path(out)) if os.path.isdir(v.path(out)) else os.remove(v.path(out))
        sealed = [a if a != "safe.vcol" else "p.sealed" for a in args]
        r = subprocess.run([*WRAP, VCOL, *sealed, "--secret-file", "t.secret"], cwd=v.dir, capture_output=True)
        assert r.returncode not in (OK, USAGE) and not os.path.exists(v.path(out)), (args, r.returncode, r.stderr)
        v(*sealed, "--secret-file", "s.secret")
        if out == "o.vcol":
            assert v.rows("cat", out)[:3] == want
        shutil.rmtree(v.path(out)) if os.path.isdir(v.path(out)) else os.remove(v.path(out))
    v("verify", "safe.vcol", "--key", "wrong.pub", code=USAGE)
    # 2. a dump holds what was asked for, and nothing else
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE p (id int primary key, name text not null, price float check (price > 0)); INSERT INTO p VALUES (1,'Ann',9.5),(2,'Bob-secret',12.25),(3,'Cy-secret',100); CREATE TABLE other (x int); INSERT INTO other VALUES (77)")
    v("set", "s.vcol", "-t", "p", "name=New", "-w", "id = 1", "--keep")
    for kind in "postgres", "mysql", "sqlite", "mongo", "redis":
        for src, t in ("p.vcol", []), ("s.vcol", ["-t", "p"]), ("s.vcol", ["-t", "main.p"]):
            v("export", src, "d", "--to", kind, *t, "-w", "id = 1", "-c", "id,price")
            text = b"".join(open(os.path.join(w, f), "rb").read() for w, _, fs in os.walk(v.path("d")) for f in fs) if kind == "mongo" else open(v.path("d"), "rb").read()
            assert b"secret" not in text and b"Ann" not in text and b"New" not in text and b"9.5" in text or kind == "mongo" and b"secret" not in text and b"New" not in text, (kind, src)
            shutil.rmtree(v.path("d")) if kind == "mongo" else os.remove(v.path("d"))
        v("export", "s.vcol", "d", "--to", kind, "-t", "p", "--at", "1", "-n", "2")
        text = b"".join(open(os.path.join(w, f), "rb").read() for w, _, fs in os.walk(v.path("d")) for f in fs) if kind == "mongo" else open(v.path("d"), "rb").read()
        assert b"Ann" in text and b"Bob" in text and b"Cy" not in text and b"New" not in text, kind
        v("export", "s.vcol", "d", "--to", kind, "-t", "p", code=DATA)
        v("export", "s.vcol", "d", "--to", kind, "-t", "p", "--force", code=DATA if kind == "mongo" else OK)
        shutil.rmtree(v.path("d")) if kind == "mongo" else os.remove(v.path("d"))
    v("export", "s.vcol", "d.sql", "--to", "sqlite", "-t", "p", "-w", "id < 3")
    assert "PRIMARY KEY" in open(v.path("d.sql")).read().upper(), "the key goes along"
    v("import", "d.sql", "back.vcol")
    assert [r["id"] for r in v.rows("cat", "back.vcol")] == [1, 2]
    v("export", "s.vcol", "e", "--to", "postgres", "-w", "id = 1", code=USAGE)
    v("export", "s.vcol", "e", "--to", "postgres", "-t", "nix", code=NOTFOUND)
    v("export", "s.vcol", "e", "--to", "postgres", "-t", "nix", "-w", "id = 1", code=NOTFOUND)
    v("export", "s.vcol", "e", "--to", "postgres", "-t", "p", "-w", "nix = 1", code=DATA)
    v("export", "s.vcol", "e", "--to", "postgres", "--db", "nix", code=NOTFOUND)
    v("export", "p.vcol", "e", "--to", "postgres", "--escape", code=USAGE)
    v("export", "p.vcol", "e.csv", "--row", "1", code=USAGE)
    v("export", "p.vcol", "e.vcol", "-n", "2")
    assert len(v.rows("cat", "e.vcol")) == 2
    assert not [x for x in os.listdir(v.dir) if x == "e" or "stage" in x], os.listdir(v.dir)
    # 3. verify looks at the database that is named
    v("db", "s.vcol", "create", "two")
    v("import", "p.csv", "s.vcol", "-t", "two.q")
    for ok in ["--db", "two"], ["--db", "main"], ["--db", "two", "-t", "q"], ["-t", "two.q"], ["-t", "p"]:
        v("verify", "s.vcol", *ok)
    v("verify", "s.vcol", "--db", "nix", code=NOTFOUND)
    v("verify", "s.vcol", "--db", "two", "-t", "p", code=NOTFOUND)
    v("verify", "p.vcol", "--db", "main", code=USAGE)
    # 4. and 5. keys: the database, and commands that mean nothing alone
    v("key", "--db", "3", "s.vcol", "SET", "a", "drei")
    assert v("key", "--db", "db3", "s.vcol", "GET", "a") == "drei\n" and v("key", "--db", "0", "s.vcol", "EXISTS", "a") == "0\n" and v("key", "s.vcol", data="SELECT 3\nGET a\n").split() == ["OK", "drei"]
    v("key", "--db", "shop", "s.vcol", "GET", "a", code=USAGE)
    v("key", "--keep", "--label", "why", "s.vcol", "SET", "a", "vier")
    v("key", "--db", "3", "--keep", "--label", "why", "s.vcol", "SET", "a", "vier")
    assert [r["label"] for r in v.rows("log", "s.vcol", "-t", "db3.keys")] == ["why"]
    v("key", "--label", "why", "s.vcol", "SET", "a", "vier", code=USAGE)
    for w in ["VCOL.KEEP"], ["SUBSCRIBE", "c"], ["psubscribe", "c*"], ["MULTI"], ["SELECT", "3"]:
        v("key", "s.vcol", *w, code=USAGE)


def documents(v):
    """the short forms of document commands, and their answers as tables; views in ls and cat"""
    v("init", "s.vcol")
    one = lambda c, **k: json.loads(v("doc", "s.vcol", c, **k))
    many = lambda c, **k: [json.loads(x) for x in v("doc", "s.vcol", c, **k).splitlines()]
    r = many("db.p.bulkWrite([{insertOne: {document: {_id: 1, a: 'x', k: 1}}}, {insertOne: {document: {_id: 2, a: 'y,z'}}}, {updateOne: {filter: {_id: 1}, update: {$set: {a: 'q'}}}}, {replaceOne: {filter: {_id: 3}, replacement: {a: 'r'}, upsert: true}}, {updateMany: {filter: {}, update: {$inc: {n: 1}}}}, {deleteOne: {filter: {_id: 2}}}])")
    assert [x["n"] for x in r] == [1, 1, 1, 1, 3, 1], r
    assert many("db.p.find().sort({_id: 1})") == [{"_id": 1, "a": "q", "k": 1, "n": 1}, {"_id": 3, "a": "r", "n": 1}]
    v("doc", "s.vcol", "db.p.bulkWrite([{insertOne: {document: {_id: 1}}}, {insertOne: {document: {_id: 4}}}])", code=DATA)
    assert one("db.p.countDocuments({_id: 4})")["n"] == 0, "ordered: the first that fails ends it"
    v("doc", "s.vcol", "db.p.bulkWrite([{insertOne: {document: {_id: 1}}}, {insertOne: {document: {_id: 4}}}], {ordered: false})", code=DATA)
    assert one("db.p.countDocuments({_id: 4})")["n"] == 1
    for bad in "[]", "{}", "[{foo: {}}]", "[{insertOne: {}}]", "[{updateOne: {filter: {}}}]", "[{deleteMany: {}}]", "[{insertOne: {document: {}}, deleteOne: {filter: {}}}]":
        v("doc", "s.vcol", "db.p.bulkWrite(%s)" % bad, code=USAGE)
    assert one("db.p.findAndModify({query: {_id: 4}, update: {$set: {a: 'n'}}, new: true})")["value"] == {"_id": 4, "a": "n"}
    one("db.p.save({_id: 4, z: 1})")
    one("db.p.save({_id: 5, z: 2})")
    one("db.p.save({z: 3})")
    assert one("db.p.find({_id: 4})") == {"_id": 4, "z": 1} and one("db.p.find({z: {$gt: 0}}).count()")["n"] == 3 and one("db.p.find({z: {$gt: 0}}).skip(1).limit(1).size()")["n"] == 1
    one("db.p.update({z: {$gt: 1}}, {$set: {w: 1}})")
    assert one("db.p.find({w: 1}).count()")["n"] == 1
    one("db.p.update({z: {$gt: 1}}, {$set: {w: 1}}, {multi: true})")
    assert one("db.p.find({w: 1}).count()")["n"] == 2
    one("db.p.remove({w: 1}, true)")
    assert one("db.p.find({w: 1}).count()")["n"] == 1
    one("db.p.remove({w: 1}, {justOne: false}); ")
    assert one("db.p.find({w: 1}).count()")["n"] == 0
    one("db.p.createIndexes([{a: 1}, {k: -1}])")
    assert [i["name"] for i in many("db.p.getIndexes()")] == ["_id_", "a_1", "k_-1"]
    st = one("db.p.stats()")
    assert st["ns"] == "main.p" and st["count"] == one("db.p.countDocuments({})")["n"] and st["nindexes"] == 3 and st["size"] > 0, st
    one("db.p.dropIndexes()")
    assert [i["name"] for i in many("db.p.getIndexes()")] == ["_id_"]
    assert one("db.stats()")["collections"] == 1 and one("db.p.scopes()")["ok"] == 1
    v("doc", "s.vcol", "db.nix.stats()", code=NOTFOUND)
    assert one("db.p.aggregate([{$match: {_id: 1}}]).toArray()")["_id"] == 1 and one("db.p.find({_id: 1}).maxTimeMS(60000)")["_id"] == 1
    v("doc", "s.vcol", "db.p.find().maxTimeMS(-1)", code=USAGE)
    assert json.loads(v("doc", "s.vcol", "db.p.find({_id: 1}).explain()")) and json.loads(v("doc", "s.vcol", "db.p.aggregate([{$limit: 1}]).explain()"))
    v("doc", "s.vcol", "db.createView('one', 'p', [{$match: {_id: 1}}])")
    assert [d["_id"] for d in map(json.loads, v("doc", "s.vcol", "db.one.find()").splitlines())] == [1]
    v("doc", "s.vcol", "db.one.insertOne({_id: 5})", code=(USAGE, FAIL, DATA, PERM))
    v("doc", "s.vcol", "db.one.drop()")
    v("doc", "s.vcol", "db.big.insertMany([" + ",".join("{_id: %d}" % k for k in range(3000)) + "])")
    at = time.time()
    v("doc", "s.vcol", "db.big.aggregate([{$lookup: {from: 'big', pipeline: [{$match: {$expr: {$eq: ['$_id', -1]}}}], as: 'x'}}]).maxTimeMS(1)", code=BUSY)
    assert time.time() - at < (60 if WRAP else 10)
    v("set", "s.vcol", "-t", "p", 'doc={"_id": 1, "kept": 1}', "--row", "0", "--keep")
    assert many("db.p.versions()") and one("db.p.diffVersions(1)")["ok"] == 1
    one("db.p.restoreVersion(1)")
    # tables of documents
    v("doc", "s.vcol", "db.q.insertMany([{_id: 1, a: 'x,y'}, {_id: 2, b: [1, 2]}, {_id: 3, a: null, c: true}])")
    assert v("doc", "s.vcol", "db.q.find().sort({_id: 1})", "--csv").splitlines() == ["_id,a,b,c", '1,"x,y",,', '2,,"[1,2]",', "3,,,true"]
    assert "_id" in v("doc", "s.vcol", "db.q.find()", "--grid").splitlines()[0] and v("doc", "s.vcol", "{count: 'q'}", "--tsv").splitlines() == ["n\tok", "3\t1.0"]
    # views
    v("sql", "s.vcol", "CREATE TABLE t (id int, name text); INSERT INTO t VALUES (1,'a''b'),(2,'b'),(3,NULL),(4,'bcd'); CREATE VIEW w AS SELECT id, name FROM t WHERE id > 1; CREATE DATABASE two")
    assert [r["form"] for r in v.rows("ls", "s.vcol") if r["table"] == "w"] == ["view"]
    assert [r["id"] for r in v.rows("cat", "s.vcol", "-t", "w")] == [2, 3, 4] and v.rows("cat", "s.vcol", "-t", "main.w", "-c", "name", "-w", "id >= 2 and name ^= b") == [{"name": "b"}, {"name": "bcd"}]
    assert [r["id"] for r in v.rows("tail", "-2", "s.vcol", "-t", "w")] == [3, 4] and [r["id"] for r in v.rows("head", "-1", "s.vcol", "-t", "w", "--skip", "1")] == [3]
    assert [r["id"] for r in v.rows("cat", "s.vcol", "-t", "w", "-w", "name is null or id = 4")] == [3, 4] and v("cut", "s.vcol", "-t", "w", "-c", "id", "--csv").split() == ["id", "2", "3", "4"]
    v("cat", "s.vcol", "-t", "w", "--at", "1", code=USAGE)
    v("grep", "b", "s.vcol", "-t", "w", code=USAGE)
    v("cat", "s.vcol", "-t", "two.w", code=NOTFOUND)
    v("cat", "s.vcol", "-t", "nix", code=NOTFOUND)
    assert "pickle" in v("help", "import") and "gob" in v("help", "import")


def machines(v):
    """types for import, and what a state machine does next"""
    m = {"states": [{"id": "new", "start": True}, {"id": "waiting", "exit": "bye", "enter": "hi"}, {"id": "paid", "end": True}, {"id": "lost"}],
         "transitions": [{"source": "new", "target": "waiting", "event": "order"}, {"source": "waiting", "target": "paid", "event": "pay", "guard": "enough", "action": "book"},
                         {"source": "waiting", "goes": "previous", "event": "pay"}, {"source": "waiting", "target": "new", "on": "time", "after": 60 * 10**9}, {"source": "waiting", "target": "lost", "on": "value", "value": "gone"}],
         "events": [{"id": "order"}, {"id": "pay"}], "functions": [{"id": "enough", "for": "guard"}, {"id": "book", "for": "action"}, {"id": "hi", "for": "enter"}, {"id": "bye", "for": "exit"}]}
    v.write("m.jsonl", "".join(json.dumps(x) + "\n" for x in ({"id": 1, "d": "2.5", "t": "2024-01-02", "b": "true", "m": m}, {"id": 2, "d": "3", "t": None, "b": "false", "m": None})))
    v("import", "m.jsonl", "plain.vcol")                                 # texts that look like numbers, dates and truths are texts
    assert [r["type"] for r in v.rows("schema", "plain.vcol")] == ["i8", "text", "text", "text", "json"] and v.rows("cat", "plain.vcol", "-c", "d,t,b")[0] == {"d": "2.5", "t": "2024-01-02", "b": "true"}
    v("import", "m.jsonl", "m.vcol", "--types", "m=machine,d=decimal:2,t=date,b=bool")
    assert [r["type"] for r in v.rows("schema", "m.vcol")] == ["i8", "decimal(2)", "datetime(D)", "bool", "machine"]
    for bad, code in ("m=nix", USAGE), ("m", USAGE), ("nix=i8", DATA), ("m=i8", DATA), ("d=machine", DATA), ("d=i8,d=i4", USAGE):
        v("import", "m.jsonl", "bad.vcol", "--types", bad, code=code)
        assert not v.exists("bad.vcol")
    step = lambda *a, **k: [json.loads(x) for x in v("step", "m.vcol", *a, "--json", **k).splitlines()]
    assert step("--event", "order")[0] == {"guard": None, "state": "waiting", "previous": "new", "exit": None, "action": None, "enter": "hi", "stay": None}
    assert [(r["guard"], r["state"]) for r in step("waiting", "--event", "pay", "--previous", "new")] == [("enough", "paid"), (None, "new")]
    assert step("waiting", "--waited", "2m")[0]["state"] == "new" and step("waiting", "--value", "gone")[0]["state"] == "lost" and step("waiting", "--value", '"gone"')[0]["state"] == "lost"
    for none in ("waiting", "--waited", "59s"), ("paid", "--event", "pay"), ("new",), ("--row", "1"), ("waiting", "--value", "3"):
        assert step(*none, code=NONE) == []
    for bad in ("waiting", "--event", "pay", "--value", "1"), ("waiting", "--waited", "long"), ("--doubts", "--event", "pay"), ("--row", "x"):
        step(*bad, code=USAGE)
    step("waiting", "--event", "pay", code=USAGE)                         # no --previous
    step("nix", code=NOTFOUND); step("--event", "nix", code=NOTFOUND); step("--row", "2", code=USAGE); step("-c", "id", code=DATA)
    v("step", "plain.vcol", code=DATA)
    assert step("--doubts") == []
    m["transitions"].pop()
    v("set", "m.vcol", "m=" + json.dumps(m), "--row", "0", "--keep")          # the machine of a change
    assert step("waiting", "--value", "gone", code=NONE) == [] and [r["name"] for r in step("--doubts", code=NONE)] == ["lost"]
    assert step("waiting", "--value", "gone", "--at", "1")[0]["state"] == "lost"


def replicas(v):
    """a copy that follows, is read, refuses changes and takes over"""
    v("init", "one.vcol")
    v("sql", "one.vcol", "CREATE TABLE t (id int primary key); INSERT INTO t VALUES (1)")
    v("replica", "one.vcol", code=NONE)
    v("replica", "one.vcol", "init", "one")
    v("replica", "one.vcol", "nix", code=USAGE); v("replica", "one.vcol", "serve", code=USAGE); v("replica", "nix.vcol", code=NOTFOUND)
    sock = os.path.join(v.dir, "s")
    where = lambda f: json.loads(v("replica", f))
    ids = lambda f: [r["id"] for r in v.rows("cat", f, "-t", "t")]
    go = lambda *a: subprocess.Popen(WRAP + [VCOL, *a], cwd=v.dir, stderr=subprocess.PIPE, stdout=subprocess.PIPE)
    run = [go("replica", "one.vcol", "serve", sock), go("replica", "two.vcol", "follow", "two", sock)]
    try:
        def level():
            p = where("one.vcol")
            end = time.time() + 60
            while not v.exists("two.vcol.repl") and time.time() < end: time.sleep(0.05)
            v("replica", "two.vcol", "wait", "%d.%d.%d" % (p["term"], p["generation"], p["transaction"]), "--seconds", "60")
        level()
        assert ids("two.vcol") == [1]
        for k in 2, 3, 4: v("sql", "one.vcol", "INSERT INTO t VALUES (%d)" % k)
        level()
        page = json.dumps({"op": "dataset", "path": "one.vcol", "command": {"do": "save", "revision": 0, "objects": [{"number": 0, "kind": "input", "name": "rate", "text": {"value": 2}}]}})
        v("work", data=page)
        end = time.time() + 60
        while not v.exists("two.dvcol") and time.time() < end: time.sleep(0.05)
        assert v("pages", "two.vcol") == v("pages", "one.vcol") != "number\tkind\tname\ttable\n"
        v("work", data=page.replace("one.vcol", "two.vcol").replace("rate", "more").replace('"revision": 0', '"revision": 1'), code=PERM)
        assert ids("two.vcol") == [1, 2, 3, 4] and where("two.vcol")["role"] == "replica" and where("one.vcol")["role"] == "primary"
        v("sql", "two.vcol", "INSERT INTO t VALUES (9)", code=PERM)
        v("replica", "two.vcol", "wait", "1.999999.0", "--seconds", "0", code=BUSY)
        v("replica", "two.vcol", "wait", "1.2", code=USAGE)
        v("replica", "none.vcol", "wait", "1.2.0", "--seconds", "60", code=4)
        shutil.copy(v.path("two.vcol.repl"), v.path("late.vcol.repl"))
        v("replica", "late.vcol", "wait", "1.2.0", "--seconds", "0", code=BUSY)
        v("replica", "one.vcol", "serve", os.path.join(v.dir, "s2"), code=BUSY)
    finally:
        for p in run: p.send_signal(signal.SIGTERM)                  # on Windows this ends it at once
        out = [p.communicate(timeout=60)[1].decode() for p in run]
    assert WINDOWS or [p.returncode for p in run] == [0, 0] and "replica 1 has come" in out[0] and "connected" in out[1] and not v.exists("s"), out
    v("replica", "two.vcol", "promote", code=USAGE)
    v("replica", "two.vcol", "promote", "--yes")
    v("sql", "two.vcol", "INSERT INTO t VALUES (5)")
    assert ids("two.vcol") == [1, 2, 3, 4, 5] and where("two.vcol")["term"] == 2
    v("replica", "one.vcol", "leave", "--yes")
    v("replica", "one.vcol", code=NONE)
    v("verify", "one.vcol", "two.vcol")


def trees_graphs(v):
    """files of other programs with trees and graphs, there and back"""
    v.write("g.graphml", '<graphml xmlns="http://graphml.graphdrawing.org/xmlns"><key id="w" for="edge" attr.name="w" attr.type="double"/><graph id="G" edgedefault="directed"><node id="a"/><node id="b"/><edge source="a" target="b"><data key="w">1.5</data></edge></graph></graphml>')
    v("import", "g.graphml", "g.vcol")
    want = v.rows("cat", "g.vcol")
    assert want[0]["about"] == {"id": "G"} or json.loads(want[0]["about"]) == {"id": "G"}
    for to in "graphml", "node-link":
        v("export", "g.vcol", "h." + to, "--to", to)
        v("import", "h." + to, "h_%s.vcol" % to, "--from", to)
        assert v.rows("cat", "h_%s.vcol" % to, "-c", "graph") == v.rows("cat", "g.vcol", "-c", "graph"), to
    assert v("export", "g.vcol", "--to", "edges").splitlines() == ["source,target,w", "a,b,1.5"]
    assert v("export", "g.vcol", "g.dot").strip() == "" and "->" in open(os.path.join(v.dir, "g.dot")).read()
    assert v("export", "g.vcol", "--to", "mtx", "--names", "weight=w").splitlines()[1:] == ["2 2 1", "1 2 1.5"]
    v("export", "g.vcol", "--to", "newick", code=DATA)
    v("export", "g.vcol", "--to", "mtx", "--strict", code=DATA)
    v("append", "g.vcol", "g.graphml")
    assert len(v.rows("cat", "g.vcol")) == 2
    v("export", "g.vcol", "--to", "mtx", code=DATA)
    assert v("export", "g.vcol", "--to", "nodes", "--row", "1").split() == ["id", "a", "b"]
    v.write("e.csv", "from,to,w\n1,2,0.5\n2,3,1\n")
    v.write("n.csv", "id,kind,name\n1,x,Ann\n2,y,Bob\n3,x,Cy\n")
    v("import", "e.csv", "e.vcol", "--from", "edges", "--names", "source=from,target=to", "--nodes", "n.csv", "--undirected")
    assert v("export", "e.vcol", "--to", "nodes").splitlines() == ["id,kind,name", "1,x,Ann", "2,y,Bob", "3,x,Cy"]
    v("import", "e.csv", "f.vcol", "--from", "edges", code=DATA)
    v("import", "e.csv", "f.vcol", "--from", "edges", "--names", "what=x", code=USAGE)
    v.write("t.nwk", "(a:1,b:2)c;\n(d,e);\n")
    v("import", "t.nwk", "t.vcol")
    assert v("export", "t.vcol", "--to", "newick").splitlines() == ["(a:1.0,b:2.0)c;", "(d,e);"]
    assert v("export", "t.vcol", "--to", "newick", "--row", "1").splitlines() == ["(d,e);"]
    v.write("bad.graphml", '<!DOCTYPE g [<!ENTITY x SYSTEM "file:///etc/passwd">]><graphml>&x;</graphml>')
    v("import", "bad.graphml", "bad.vcol", code=DATA)
    assert not os.path.exists(os.path.join(v.dir, "bad.vcol"))


def safety(v):
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol")
    fp = v("keygen", "me").strip()
    v("keygen", "me", "--secret")
    v.write("pw", "secret\n")
    v("keygen", "pw1", "--password-file", "pw")
    v("sign", "p.vcol", "-k", "pw1.key", code=FAIL)
    v("sign", "p.vcol", "-k", "pw1.key", "--password-file", "pw")
    v("check", "p.vcol", "-k", "me.pub", code=CORRUPT)
    v("check", "p.vcol", "-k", "pw1.pub")
    v("cp", "p.vcol", "safe.vcol", "--safe", "--hashes")
    assert len(v.rows("cat", "safe.vcol", "--untrusted")) == 4
    v("cat", "safe.vcol", "--untrusted", "--key", "me.pub", code=NOTFOUND)
    assert v("sign", "safe.vcol", "-k", "me.key", "--inside", "--name", "safe.vcol", "--version", "3").strip() == fp
    assert v("check", "safe.vcol", "-k", "me.pub", "--inside", "--version", "3").strip() == fp
    v("check", "safe.vcol", "-k", "me.pub", "--inside", "--version", "4", code=CORRUPT)
    assert len(v.rows("cat", "safe.vcol", "--untrusted", "--key", "me.pub")) == 4
    v("cat", "safe.vcol", code=CORRUPT)
    v("seal", "p.vcol", "x.vcolx", "--secret-file", "me.secret")
    if os.name == "nt":                                                # no way to lock a process in yet
        v("cat", "p.vcol", "--untrusted", code=FAIL)
    else:                                                              # packed: unpacked by the locked process, the signature and the secret proven first
        assert len(v.rows("cat", "p.vcol", "--untrusted")) == 4 and len(v.rows("cat", "p.vcol", "--untrusted", "--key", "pw1.pub")) == 4
        v("cat", "p.vcol", "--untrusted", "--key", "me.pub", code=(CORRUPT, FAIL, NOTFOUND))
        assert len(v.rows("cat", "x.vcolx", "--untrusted", "--secret-file", "me.secret")) == 4
    v("seal", "p.vcol", "x.vcolx", "--secret-file", "me.secret", code=DATA)
    assert v.rows("file", "x.vcolx")[0]["kind"] == "vcol: encrypted" and len(v.rows("cat", "x.vcolx", "--secret-file", "me.secret")) == 4
    v("cat", "x.vcolx", code=CORRUPT)
    v("unseal", "x.vcolx", "back.vcol", "--secret-file", "me.secret")
    assert open(v.path("back.vcol"), "rb").read() == open(v.path("p.vcol"), "rb").read()
    v("sum", "p.vcol", "-o", "sums")
    v("sum", "--check", "sums")
    v("repair", "p.vcol", "--protect", "10")
    v("repair", "p.vcol")
    v("sum", "--check", "sums", code=NONE)
    b = bytearray(open(v.path("p.vcol"), "rb").read())
    b[300:304] = b"ZZZZ"
    v.write("p.vcol", bytes(b))
    v("verify", "p.vcol", code=CORRUPT)
    v("repair", "p.vcol", code=NONE)
    v("repair", "p.vcol", "--fix", code=USAGE)
    v("repair", "p.vcol", "--fix", "--backup", "p.bak")
    v("verify", "p.vcol")
    env = {"VCOL_AUDIT": v.path("trail.jsonl"), "VCOL_AUDIT_KEY": v.path("me.key")}
    v("init", "s.vcol", env=env)
    v("sql", "s.vcol", "CREATE TABLE c (id int); INSERT INTO c VALUES (1)", env=env)
    assert any(r["what"] == "signed marks" and int(r["value"]) >= 1 for r in v.rows("audit", "verify", "trail.jsonl", "--key", "me.pub"))
    t = open(v.path("trail.jsonl"), encoding="utf-8").read()
    v.write("trail.jsonl", t.replace("s.vcol", "t.vcol", 1))
    v("audit", "verify", "trail.jsonl", "--key", "me.pub", code=CORRUPT)
    v("wc", "back.vcol", env={"VCOL_LOG": "trace", "VCOL_LOG_DIR": v.path("logs")})
    logs = [x for x in os.listdir(v.path("logs")) if x.endswith(".log")]
    assert logs and os.path.getsize(os.path.join(v.path("logs"), logs[0])), logs


def rescue(v):
    """old values, unfinished writes, changes taken back, values kept for some days"""
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol")
    v("append", "p.vcol", "p.csv")
    good = open(v.path("p.vcol"), "rb").read()
    v("append", "p.vcol", "p.csv")
    more = open(v.path("p.vcol"), "rb").read()
    assert more[: len(good)] == good and len(v.rows("cat", "p.vcol")) == 12
    v("repair", "p.vcol", "--rescue", code=NONE)
    # a program was killed while it wrote
    v.write("p.vcol", more[:-40])
    v("repair", "p.vcol", code=NONE)
    assert "--fix" in v.err
    v("repair", "p.vcol", "--fix", "-y")
    assert "--rescue" in v.err and open(v.path("p.vcol"), "rb").read() == good
    r = v.rows("repair", "p.vcol", "--rescue")
    assert len(r) == 1 and int(r[0]["number"]) == 1 and int(r[0]["rows"]) == 4 and r[0]["what"] == "rows", r
    v("repair", "p.vcol", "--rescue", "--add", "2", code=NOTFOUND)
    v("repair", "p.vcol", "--rescue", "--add", "1")
    assert [x["id"] for x in v.rows("cat", "p.vcol")] == [1, 2, 3, 4] * 3
    v("repair", "p.vcol", "--add", "1", code=USAGE)
    v("repair", "p.vcol", "--rescue", "--fix", code=USAGE)
    # the last change is taken back, while its old values are there
    v("append", "p.vcol", "p.csv")
    v("restore", "p.vcol", code=USAGE)
    v("restore", "p.vcol", "--undo", code=USAGE)
    v("restore", "p.vcol", "--undo", "-y")
    assert len(v.rows("cat", "p.vcol")) == 12
    v("rm", "p.vcol", "-w", "id = 2", "-y")
    v("restore", "p.vcol", "--undo", "-y", code=NOTFOUND)
    v("stat", "p.vcol")
    assert "still in its bytes" not in v.err
    # kept for some days
    v("set", "p.vcol", "price=1.5", "-w", "id = 1", "--keep-days", "5")
    log = v.rows("log", "p.vcol")
    assert len(log) == 1 and log[0]["until"] > log[0]["time"], log
    assert v.rows("cat", "p.vcol", "--at", "1")[0]["price"] == 9.5
    v("restore", "p.vcol", "1", "--keep")
    assert v.rows("cat", "p.vcol")[0]["price"] == 9.5 and v.rows("log", "p.vcol")[0]["until"] is None
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE c (id int, w int); INSERT INTO c VALUES (1, 5), (2, 6)")
    v("sql", "s.vcol", "UPDATE c SET w = 7 WHERE id = 1", "--keep-days", "3")
    assert v.rows("log", "s.vcol", "-t", "c")[0]["until"]
    # every row, in a table of a database file and in a plain file
    v("rm", "s.vcol", "-t", "c", "--all", "--keep-days", "3")
    assert v.rows("cat", "s.vcol", "-t", "c") == [] and v.rows("log", "s.vcol", "-t", "c")[0]["rows"] == 2
    v("restore", "s.vcol", "2", "-t", "c", "--keep")
    assert [r["w"] for r in v.rows("cat", "s.vcol", "-t", "c")] == [7, 6]
    v("rm", "p.vcol", "--all", "--keep")
    assert v.rows("cat", "p.vcol") == [] and v.rows("log", "p.vcol")
    v("verify", "p.vcol")
    v("restore", "p.vcol", str(v.rows("log", "p.vcol")[0]["version"]), "-y")
    assert len(v.rows("cat", "p.vcol")) == 9
    # keys
    v("key", "s.vcol", "SET a 1")
    v("key", "s.vcol", "--keep-days", "3", "SET a 2")
    assert v.rows("log", "s.vcol", "-t", "db0.keys")[0]["until"]
    v("key", "s.vcol", "--keep-days", "3", "FLUSHALL")
    v("restore", "s.vcol", str(v.rows("log", "s.vcol", "-t", "db0.keys")[0]["version"]), "-t", "db0.keys", "-y")
    assert "2" in v("key", "s.vcol", "GET a")
    # several commands, one of which can keep nothing
    v.write("z.csv", "id,x\n1,p\n2,q\n3,r\n")
    v("import", "z.csv", "s.vcol", "-t", "z")
    v("fold", "s.vcol", "-t", "z", "--storage", '{"safe":true}')
    text = "UPDATE c SET w = w + 1 WHERE id = 1; DELETE FROM z WHERE id = 1; UPDATE c SET w = w + 1 WHERE id = 2"
    had = len(v.rows("log", "s.vcol", "-t", "c"))
    v("sql", "s.vcol", text, "--keep-days", "3", code=FAIL)
    assert "command 2 failed" in v.err and "--from 2 goes on there" in v.err and len(v.rows("cat", "s.vcol", "-t", "z")) == 3
    v("sql", "s.vcol", text, "--keep-days", "3", "--from", "2", "--for-good", "2")
    assert [r["w"] for r in v.rows("cat", "s.vcol", "-t", "c")] == [8, 7] and len(v.rows("cat", "s.vcol", "-t", "z")) == 2
    assert len(v.rows("log", "s.vcol", "-t", "c")) == had + 2 and not v.rows("log", "s.vcol", "-t", "z")


def together(v):
    """several programs change one table at the same time: nothing is lost, nothing hangs"""
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE c (id int primary key, w int)")
    n, each = 4, 6

    def writer(w):
        for k in range(each):
            for _ in range(200):
                r = subprocess.run([*WRAP, VCOL, "sql", "s.vcol", "INSERT INTO c VALUES (%d, %d)" % (w * 100 + k, w)], cwd=v.dir, capture_output=True, timeout=600)
                if r.returncode != BUSY:
                    break
                time.sleep(0.01)
            assert r.returncode == OK, r.stderr

    def reader(_):
        for _ in range(each):
            r = subprocess.run([*WRAP, VCOL, "sql", "s.vcol", "SELECT count(*) FROM c"], cwd=v.dir, capture_output=True, timeout=600)
            assert r.returncode == OK, r.stderr

    with ThreadPoolExecutor(n + 1) as x:
        for f in [x.submit(writer, w) for w in range(n)] + [x.submit(reader, 0)]:
            f.result()
    assert v.rows("wc", "s.vcol")[0]["rows"] == n * each
    v("verify", "s.vcol")


def terminal(v):
    """the shell on a terminal: editing, history, Tab, Ctrl+C"""
    if WINDOWS:
        return
    import pty, select, signal
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE parcels (id int, state text); INSERT INTO parcels VALUES (1, 'new')")
    pid, fd = pty.fork()
    if not pid:
        os.chdir(v.dir)
        os.environ["TERM"] = "xterm"
        cmd = [*WRAP, VCOL, "shell", "s.vcol", "--history", "hist"]
        os.execvp(cmd[0], cmd)
    seen = b""

    def until(text, limit=60):
        nonlocal seen
        end = time.time() + limit
        while text not in seen:
            assert time.time() < end, (text, seen[-600:])
            if select.select([fd], [], [], 0.2)[0]:
                try:
                    seen += os.read(fd, 65536)
                except OSError:
                    break
        assert text in seen, (text, seen[-600:])
        seen = seen[seen.index(text) + len(text):]

    prompt = b"\x1b[?2004h\rmain sql> "  # a new line; every key draws the words again
    until(prompt)
    os.write(fd, b"SELECT * FROM parc\t")
    until(b"parcels")
    os.write(fd, b" WHERE sta\t")
    until(b"state")
    os.write(fd, b" = 'new'\x01\x05;\r")
    until(b"new")
    until(prompt)
    os.write(fd, "SELECT 'xü'\x7f\x7fy';\r".encode())
    until(b"xy")
    until(prompt)
    os.write(fd, b"\x1b[A\x1b[A\r")  # the first command again
    until(b"new")
    until(prompt)
    os.write(fd, b"SELECT\r")
    until(b"main sql. ")
    os.write(fd, b"\x03")
    until(b"^C")
    until(prompt)
    os.write(fd, b"SELECT count(*) + 40 AS a FROM parcels;\rSELECT 7 * 11 AS b;\rSELECT 7 * 13 AS c;\r")  # typed ahead: nothing is lost
    until(b"77")
    until(b"91")
    until(prompt)
    os.write(fd, b"WITH RECURSIVE t(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM t WHERE n < 100000000) SELECT count(*) FROM t;\r")
    time.sleep(3 if WRAP else 0.7)
    os.write(fd, b"\x03")
    until(prompt)
    os.write(fd, b"\\q\r")
    end = time.time() + 60
    while time.time() < end:
        p, st = os.waitpid(pid, os.WNOHANG)
        if p:
            break
        if select.select([fd], [], [], 0.1)[0]:
            try:
                os.read(fd, 65536)
            except OSError:
                pass
    else:
        os.kill(pid, signal.SIGKILL)
        raise AssertionError("the shell does not end")
    assert os.WIFEXITED(st) and os.WEXITSTATUS(st) == 0, st
    h = open(v.path("hist"), encoding="utf-8").read()
    assert "SELECT * FROM parcels WHERE state = 'new';" in h, h
    assert os.stat(v.path("hist")).st_mode & 0o777 == 0o600


def work(v):
    """many tasks at once, by the workers of the library"""
    v.write("w.csv", CSV)
    v("import", "w.csv", "w.vcol")
    lines = [{"op": "append", "path": "w.vcol", "from": "w.csv"} for _ in range(8)] + [{"op": "compact", "path": "w.vcol"}, {"op": "copy", "path": "w.csv", "to": "x.csv"}]
    v.write("tasks", "# a remark\n\n" + "".join(json.dumps(x) + "\n" for x in lines))
    out = [json.loads(x) for x in v("work", "tasks", "--jobs", "4").splitlines()]
    assert sorted(x["task"] for x in out) == list(range(1, 11)) and all(x["ok"] for x in out), out
    assert [x["task"] for x in out if x["op"] in ("append", "compact")] == list(range(1, 10)), "changes of one file in their order"
    assert len(v.rows("cat", "w.vcol")) == 36
    v.write("tasks", json.dumps({"op": "read", "path": "w.vcol", "columns": ["id"], "start": 2, "count": 3, "order": "stack"}) + "\n" + json.dumps({"op": "count", "path": "w.vcol", "priority": 7}))
    out = {x["op"]: x for x in map(json.loads, v("work", "tasks").splitlines())}
    assert out["read"]["result"] == {"rows": 36, "data": [{"id": 3}, {"id": 4}, {"id": 1}]} and out["count"]["result"] == 36, out
    v.write("tasks", 'no task\n{"op":"nothing"}\n{"op":"count","path":"w.vcol"}\n')
    out = [json.loads(x) for x in v("work", "tasks", code=USAGE).splitlines()]
    assert [x["ok"] for x in out] == [True] and "line 1" in v.err and "line 2" in v.err, (out, v.err)
    v.write("tasks", '{"op":"count","path":"none.vcol"}\n')
    out = json.loads(v("work", "tasks", code=NOTFOUND))
    assert not out["ok"] and out["name"] and "none.vcol" in out["error"], out
    state = json.loads(v("work", "--state"))
    assert -1 <= state["card_use"] <= 100, state
    may = state["may"]
    assert may["calculate"] >= 2 and may["wait"] >= 4 and may["bytes"] >= 16 << 20, may


def archive_small(v):
    """many small changes do not leave a small archive many times as large, and nothing is lost when several programs make them at once"""
    os.makedirs(v.path("d"))
    for k in range(200):
        with open(v.path("d/f%d.txt" % k), "w") as f:
            f.write("".join("%d\n" % n for n in range(k, k + 150)))
    v("archive", "a.vcol", "pack", "d")
    first = os.path.getsize(v.path("a.vcol"))
    data = {}
    for k in range(24):
        data["n%d" % k] = hashlib.sha512(b"%d" % k).digest() * 2 + os.urandom(400)
        with open(v.path("n%d" % k), "wb") as f:
            f.write(data["n%d" % k])
    for k in range(12):
        v("archive", "a.vcol", "put", "n%d" % k)
    size = os.path.getsize(v.path("a.vcol"))
    assert size < 4 * first + 60000, (first, size)
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda k: v("archive", "a.vcol", "put", "n%d" % k), range(12, 24)))
    v("archive", "a.vcol", "test")
    v("archive", "a.vcol", "unpack", "out")
    for n, b in data.items():
        with open(v.path("out/" + n), "rb") as f:
            assert f.read() == b, n
    assert len(os.listdir(v.path("out"))) == 224
    os.makedirs(v.path("g"))
    for k in range(6):
        with open(v.path("g/r%d.bin" % k), "wb") as f:
            f.write(os.urandom(900000))
    v("archive", "g.vcol", "pack", "g")
    for k in range(4):
        v("archive", "g.vcol", "rm", "r%d.bin" % k, "--yes")
        left = 900000 * (5 - k)
        assert os.path.getsize(v.path("g.vcol")) < 2 * left + 200000, (k, os.path.getsize(v.path("g.vcol")))
    v("archive", "g.vcol", "test")
    for k in (4, 5):
        v("archive", "g.vcol", "unpack", "g%d" % k, "r%d.bin" % k)
        assert open(v.path("g%d/r%d.bin" % (k, k)), "rb").read() == open(v.path("g/r%d.bin" % k), "rb").read()
    assert not [n for n in os.listdir(v.path(".")) if n.startswith("a.vcol") and n not in ("a.vcol", "a.vcol.lock", "a.vcol.readers")], os.listdir(v.path("."))


def archive(v):
    """a folder as one file"""
    src = v.path("docs")
    os.makedirs(os.path.join(src, "notes", "old"))
    text = "".join("line %d of the plan\n" % k for k in range(3000)).encode()
    files = {"plan.md": text, "notes/a.md": b"alpha\nBeta\n", "notes/old/b.bin": bytes(range(256)) * 40, "empty": b"", "same.md": text}
    for name, data in files.items():
        with open(os.path.join(src, *name.split("/")), "wb") as f:
            f.write(data)

    def bytes_of(folder):
        out = {}
        for root, _, names in os.walk(folder):
            for n in names:
                p = os.path.join(root, n)
                out[os.path.relpath(p, folder).replace(os.sep, "/")] = open(p, "rb").read()
        return out

    v("archive", "d.vcol", "pack", "docs")
    v("archive", "d.vcol", "pack", "docs", code=DATA)  # it is there already
    assert os.path.getsize(v.path("d.vcol")) < sum(map(len, files.values()))
    assert {r["path"] for r in v.rows("archive", "d.vcol", "list") if r["kind"] == "file"} == set(files)
    assert {r["path"] for r in v.rows("ls", "d.vcol")} == {"plan.md", "same.md", "empty", "notes"}
    assert "archive" in v("file", "d.vcol")
    v("verify", "d.vcol")
    v("archive", "d.vcol", "test")
    v("archive", "d.vcol", "unpack", "out")
    assert bytes_of(v.path("out")) == files
    v("archive", "d.vcol", "unpack", "out", code=DATA)  # nothing is replaced
    v("archive", "d.vcol", "unpack", "out", "--force")
    v("archive", "d.vcol", "unpack", "some", "notes/old")
    assert set(bytes_of(v.path("some"))) == {"notes/old/b.bin"}
    assert v("archive", "d.vcol", "cat", "notes/a.md").replace("\r", "") == "alpha\nBeta\n"
    assert {r["path"] for r in v.rows("archive", "d.vcol", "find", "**/*.md")} >= {"notes/a.md"}
    v("archive", "d.vcol", "find", "*.zip", code=NONE)
    hits = v.rows("archive", "d.vcol", "grep", "-i", "beta")
    assert [(r["path"], r["line"], r["text"]) for r in hits] == [("notes/a.md", 2, "Beta")], hits
    v.write("new.md", "a new text\n")
    v("archive", "d.vcol", "put", "new.md", "notes/new.md")
    v("archive", "d.vcol", "mv", "notes/new.md", "new.md")
    assert v("archive", "d.vcol", "cat", "new.md").strip() == "a new text"
    v("archive", "d.vcol", "rm", "new.md", code=USAGE)
    v("archive", "d.vcol", "rm", "new.md", "notes", "--yes")
    v("archive", "d.vcol", "cat", "new.md", code=NOTFOUND)
    v("archive", "d.vcol", "clean")
    v("archive", "d.vcol", "repack")
    v("archive", "d.vcol", "repack", "e.vcol")
    info = {r["what"]: r["value"] for r in v.rows("archive", "e.vcol", "info")}
    assert info["files"] == 3 and info["bytes"] == 2 * len(text), info
    v("archive", "d.vcol", "nix", code=USAGE)
    v("archive", "none.vcol", code=NOTFOUND)
    lines = [{"op": "archive", "do": "list", "path": "d.vcol", "depth": 1}, {"op": "archive", "do": "put", "path": "d.vcol", "name": "x/y.md", "text": "from a task"}]
    v.write("tasks", "".join(json.dumps(x) + "\n" for x in lines))
    out = [json.loads(x) for x in v("work", "tasks").splitlines()]
    assert len(out) == 2 and all(x["ok"] for x in out), out
    v.write("tasks", json.dumps({"op": "archive", "do": "read", "path": "d.vcol", "name": "x/y.md"}) + "\n")
    assert json.loads(v("work", "tasks"))["result"] == {"bytes": 11, "text": "from a task"}


def branches(v):
    """versions beside a file; the program vcol-ver is the same code"""
    v.write("s.csv", CSV)
    v("import", "s.csv", "s.vcol")
    before = v("cat", "s.vcol")
    v("ver", "s.vcol", "init")
    v("ver", "s.vcol", "branch", "dev")
    v("set", "s.vcol@dev", "price=1.5", "-w", "id = 2")
    v("ver", "s.vcol", "status", "dev", code=NONE)
    v("ver", "s.vcol", "commit", "dev", "-m", "new price")
    assert v("cat", "s.vcol@main") == before == v("cat", "s.vcol") == v("cat", "s.vcol@dev~1") and [r["price"] for r in v.rows("cat", "s.vcol@dev")] == [9.5, 1.5, 100, 7]
    v("ver", "s.vcol", "compare", "main", "dev", code=NONE)
    assert "new price" in v("ver", "s.vcol", "log", "dev")
    v("ver", "s.vcol", "merge", "dev", "--into", "main")
    assert v("cat", "s.vcol") == v("cat", "s.vcol@dev")
    v("ver", "s.vcol", "compare", "main", "dev")
    # both change one cell: somebody has to decide
    v("set", "s.vcol", "price=2", "-w", "id = 1")
    v("ver", "s.vcol", "commit", "main", "-m", "two")
    v("set", "s.vcol@dev", "price=3", "-w", "id = 1")
    v("ver", "s.vcol", "commit", "dev", "-m", "three")
    v("ver", "s.vcol", "merge", "dev", "--into", "main", code=NONE)
    assert [r["price"] for r in v.rows("cat", "s.vcol")][0] == 2
    v("ver", "s.vcol", "resolve", "--all", "theirs")
    v("ver", "s.vcol", "finish")
    assert [r["price"] for r in v.rows("cat", "s.vcol")][0] == 3
    v("ver", "s.vcol", "verify")
    v("ver", "s.vcol", "export", "1", "one.vcol")
    assert v("cat", "one.vcol") == before
    # another name: its versions go along, and nothing stays behind
    log = v("ver", "s.vcol", "log", "main")
    v("mv", "s.vcol", "r.vcol")
    assert not v.exists("s.versions") and not v.exists("s.vcol") and v.exists("r.versions") and v("ver", "r.vcol", "log", "main") == log and v("cat", "r.vcol@1") == before
    v("ver", "r.vcol", "verify")


def viewers(v):
    """tables, pictures and sounds of any format: vcol data, vcol media (tests/viewers.py has the viewers themselves)"""
    v.write("s.csv", CSV)
    assert "Bob" in v("data", "s.csv") and "12.25" in v("data", "s.csv") and "Bob" not in v("data", "s.csv", "--at", "2", "-n", "1")
    v("import", "s.csv", "s.vcol")
    v("data", "s.vcol", code=(FAIL, DATA, USAGE))  # that is what cat and sql are for
    v("data", "none.csv", code=NOTFOUND)
    v.write("p.ppm", b"P6\n4 2\n255\n" + bytes(range(24)))
    assert "4" in v("media", "p.ppm")
    v("media", "p.ppm", "--do", '{"do":"turn","degrees":90}', "--save", "q.png")
    assert open(v.path("q.png"), "rb").read(24)[16:] == b"\0\0\0\2\0\0\0\4"
    v("media", "p.ppm", "--do", '{"do":"nothing"}', "--save", "x.png", code=(FAIL, USAGE))
    assert not v.exists("x.png")


def parted_versions(v):
    """a version that is stored as what changed, of an archive and of a database with a partitioned table, as a file of its own"""
    os.makedirs(v.path("one")), os.makedirs(v.path("two"))
    v.write("one/a.log", os.urandom(60000))      # a very small archive would be stored whole: that takes less than its changes
    v.write("two/b.log", "two\n")
    v("archive", "b.vcol", "pack", "one")
    v("ver", "b.vcol", "init")
    v("archive", "b.vcol", "put", "two")
    v("ver", "b.vcol", "commit", "-m", "x")
    v("ver", "b.vcol", "branch", "dev")
    v.write("two/c.log", "three\n")
    v("archive", "b.vcol@dev", "put", "two")
    v("ver", "b.vcol", "commit", "dev", "-m", "y")
    v.write("one/m.log", "four\n")
    v("archive", "b.vcol", "put", "one/m.log")
    v("ver", "b.vcol", "commit", "main", "-m", "z")
    diffs = 0
    for n in (1, 2, 3, 4):
        v("ver", "b.vcol", "export", "@%d" % n, "e%d.vcol" % n)
        head = open(v.path("e%d.vcol" % n), "rb").read(384)
        assert head[50] & 0x38 == 0x28
        if n == 4:
            assert head[51] & 32 and any(head[256:320]) and not any(head[320:384])  # made again out of changes: a new file with an identity
        v("archive", "e%d.vcol" % n, "test")
        diffs += open(v.path("b.versions/%d.vcol" % n), "rb").read(256)[51] & 8 != 0
    assert diffs, "none of them was stored as a difference"
    names = [x.split("\t")[0] for x in v("archive", "e4.vcol", "list").splitlines()[1:]]
    assert sorted(names) == ["a.log", "m.log", "two", "two/b.log"], names
    assert v("archive", "e4.vcol", "cat", "m.log") == "four\n"
    for n, want in ((1, ["a.log"]), (2, ["a.log", "two", "two/b.log"]), (3, ["a.log", "two", "two/b.log", "two/c.log"]), ("dev~1", ["a.log", "two", "two/b.log"])):
        assert sorted(x.split("\t")[0] for x in v("archive", "b.vcol@%s" % n, "list").splitlines()[1:]) == want, n      # looked at without taking it out
    assert v("archive", "b.vcol@2", "cat", "two/b.log") == "two\n"
    v("archive", "b.vcol@2", "put", "one/m.log", code=4)
    v("archive", "b.vcol@dev", "put", "one/m.log")
    assert "m.log" in v("archive", "b.vcol@dev", "list")                         # the working file of the branch, as before
    # emptied, and never filled: a partitioned table without a partition
    v("archive", "b.vcol", "rm", "a.log", "m.log", "two", "-y")
    v("archive", "b.vcol", "clean")
    v("ver", "b.vcol", "commit", "main", "-m", "empty")
    v("ver", "b.vcol", "export", "@5", "e5.vcol")
    v("archive", "e5.vcol", "put", "one/m.log")
    assert v("archive", "e5.vcol", "cat", "m.log") == "four\n"
    # a file system: each version as it was then
    v("fs", "s.vcol", "make")
    v("ver", "s.vcol", "init")
    texts = [None, "one\n", "one\n" * 9000, "three\n"]
    for n in (2, 3, 4):
        v.write("x.txt", texts[n - 1])
        v("fs", "s.vcol", "put", "x.txt", "/x.txt")
        v("ver", "s.vcol", "commit", "-m", "x")
    v("fs", "s.vcol", "rm", "/x.txt", "-y")
    v("fs", "s.vcol", "clean")
    v("ver", "s.vcol", "commit", "-m", "x")
    for n in (1, 2, 3, 4, 5):
        v("ver", "s.vcol", "export", "@%d" % n, "s%d.vcol" % n)
        v("fs", "s%d.vcol" % n, "check")
        if n in (2, 3, 4):
            assert v("fs", "s%d.vcol" % n, "cat", "/x.txt") == texts[n - 1] == v("fs", "s.vcol@%d" % n, "cat", "/x.txt"), n
        else:
            v("fs", "s%d.vcol" % n, "put", "x.txt", "/new.txt")
            assert v("fs", "s%d.vcol" % n, "cat", "/new.txt") == texts[3], n
    # bytes in data files beside it would be missing in every version: refused, and said
    v("fs", "s.vcol", "data-files", "16M")
    with open(v.path("big"), "wb") as f:
        f.write(os.urandom(40 << 20))
    v("fs", "s.vcol", "put", "big", "/big")
    assert os.path.isdir(v.path("s.vcol.data"))
    v("ver", "s.vcol", "commit", "-m", "x", code=3)
    assert "s.vcol.data" in v.err, v.err
    v("init", "d.vcol")
    v("sql", "d.vcol", "CREATE TABLE t (id int, day int, note text) PARTITION BY RANGE (day) STEP 40")
    note = lambda k: hashlib.sha256(b"%d" % k).hexdigest()
    row = lambda k: "(%d, %d, '%s')" % (k, k % 100, note(k))
    for k in range(0, 5000, 1000):
        v("sql", "d.vcol", "INSERT INTO t VALUES " + ", ".join(map(row, range(k, k + 1000))))
    v("ver", "d.vcol", "init")
    for n in (5000, 5001, 5002):
        v("sql", "d.vcol", "INSERT INTO t VALUES " + row(n))
        v("ver", "d.vcol", "commit", "-m", "r%d" % n)
    v("ver", "d.vcol", "export", "@3", "f.vcol")
    assert open(v.path("d.versions/3.vcol"), "rb").read(256)[51] & 8
    ask = "SELECT count(*), sum(id), max(note) FROM t"
    assert v("sql", "f.vcol", ask, "--tsv").split()[-3:] == ["5002", str(sum(range(5002))), max(map(note, range(5002)))], v("sql", "f.vcol", ask, "--tsv")
    # tables without a row keep their columns and types
    v("init", "n.vcol")
    v("sql", "n.vcol", "CREATE TABLE e (id int PRIMARY KEY, d date NOT NULL, x numeric(12,2), t text[]); CREATE TABLE p (id int, day int, note text) PARTITION BY RANGE (day) STEP 40; "
      "CREATE TABLE full_ (a text, b timestamp); INSERT INTO p VALUES (1, 2, 'x'); INSERT INTO full_ SELECT md5(g::text), '2026-01-02' FROM generate_series(1, 30000) AS s(g)")
    v("ver", "n.vcol", "init")
    v("sql", "n.vcol", "DELETE FROM p; INSERT INTO full_ VALUES ('1', '2026-01-03')")
    v("ver", "n.vcol", "commit", "-m", "x")
    ask = "SELECT table_name, column_name, data_type, is_nullable FROM information_schema.columns WHERE table_schema = 'main' ORDER BY 1, 2"
    want = v("sql", "n.vcol", ask, "--tsv")
    for n in (1, 2):
        v("ver", "n.vcol", "export", "@%d" % n, "n%d.vcol" % n)
        assert v("sql", "n%d.vcol" % n, ask, "--tsv") == want, (n, v("sql", "n%d.vcol" % n, ask, "--tsv"), want)
        v("sql", "n%d.vcol" % n, "INSERT INTO e VALUES (1, '2026-01-01', 1.5, ARRAY['a']); INSERT INTO p VALUES (3, 90, 'y')")
    assert len(want.splitlines()) > 8 and open(v.path("n.versions/2.vcol"), "rb").read(256)[51] & 8
    v("verify", "f.vcol")


def app_of(v):
    """vcol app --of: pages of an app that is not in this program are refused before anything is served"""
    v("app", ".", "--of", "nothing", "--no-browser", code=USAGE)
    if not os.path.exists(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../backend/utils/app/apps.h")):
        v("app", ".", "--of", "hub", "--no-browser", code=(FAIL, USAGE, 4, 5, 6, 7, 8))


def search(v):
    """vcol search: files, archives, file systems, tables, versions. What a file is stands in its header"""
    v.write("a.log", "".join("line %d %s\n" % (k, "needle=%d" % k if k % 100 == 7 else "hay") for k in range(3000)))
    out = v("search", r"needle=(\d+)$", "a.log")
    assert len(out.splitlines()) == 30 and "a.log:8:" in out and "needle=2907" in out, out
    assert v("search", "NEEDLE", "a.log", code=1) == "" and len(v("search", "NEEDLE", "a.log", "-i").splitlines()) == 30
    assert len(v("search", "needle", "a.log", "-n", "4").splitlines()) == 4 and v("search", "needle", "a.log", "-c").strip().endswith(":30")
    v("search", "a(b", "a.log", code=(FAIL, USAGE))
    v("search", "x", "none.log", code=(FAIL, NOTFOUND))
    os.mkdir(v.path("logs"))
    v.write("logs/a.log", open(v.path("a.log")).read())
    v("archive", "b.vcol", "pack", "logs")
    v("fs", "f.vcol", "make")
    v("fs", "f.vcol", "put", "a.log", "/a.log")
    v.write("t.csv", "id,note\n" + "".join("%d,%s\n" % (k, "a needle here" if k == 5 else "hay") for k in range(50)))
    v("import", "t.csv", "t.vcol")
    head = lambda n: open(v.path(n), "rb").read(256)
    assert (head("f.vcol")[50] & 0x38, head("b.vcol")[50] & 0x38, head("t.vcol")[50] & 0x38) == (0x30, 0x28, 0)
    assert "file system" in v("ls") and "archive" in v("ls")
    for f in ("b.vcol", "f.vcol"):
        out = v("search", "needle=", f)
        assert len(out.splitlines()) == 30 and "a.log:8:" in out, out
        assert v("search", "needle=", f, "--name", "*.txt", code=1) == ""
    assert "[5]" in v("search", "needle", "t.vcol") and "needle here" in v("search", "needle", "t.vcol")
    # it stays one, also when it is written anew
    v("fs", "f.vcol", "rm", "/a.log")
    v("vacuum", "f.vcol")
    assert head("f.vcol")[50] & 0x38 == 0x30


def data_files(v):
    """a file system whose bytes lie in files beside it: copies, packages and another name take them along, or say that they cannot"""
    v("fs", "g.vcol", "make")
    v("fs", "g.vcol", "data-files", "16M")
    want = {}
    for k in range(4):
        want["/z%d" % k] = os.urandom(9 << 20)
        with open(v.path("z"), "wb") as f:
            f.write(want["/z%d" % k])
        v("fs", "g.vcol", "put", "z", "/z%d" % k)
    parts = sorted(os.listdir(v.path("g.vcol.data")))
    assert "2.vcol" in parts, parts

    def whole(file):
        v("fs", file, "check")
        for name, x in want.items():
            assert v("fs", file, "cat", name, raw=True) == x, (file, name)
    v("cp", "g.vcol", "cp.vcol")
    v("backup", "g.vcol", "bk.vcol")
    v("vacuum", "g.vcol", "vac.vcol")
    for file in "cp.vcol", "bk.vcol", "vac.vcol":
        whole(file)
    v("backup", "g.vcol", "bk.vcol", code=8)
    os.unlink(v.path("bk.vcol"))
    v("backup", "g.vcol", "bk.vcol", code=8)                                 # its data files are still there: nothing is written over
    assert not os.path.exists(v.path("bk.vcol")) and len(os.listdir(v.path("bk.vcol.data"))) >= 2
    v("mv", "cp.vcol", "bk.vcol", code=8)
    whole("cp.vcol")
    v("mv", "cp.vcol", "other.vcol")
    whole("other.vcol")
    assert not os.path.exists(v.path("cp.vcol.data"))
    v("pkg", "g.vcol", "-o", "one.pkg.vcol")
    v("pkg", "unpack", "one.pkg.vcol", "out")
    whole("out/g.vcol")
    os.makedirs(v.path("all"))
    v("cp", "g.vcol", "all/g.vcol")
    v("pkg", "all", "-o", "all.pkg.vcol")
    v("pkg", "unpack", "all.pkg.vcol", "out2")
    whole("out2/g.vcol")
    v("fs", "g.vcol", "put", "z", "/new")                                    # a copy is on its own
    whole("vac.vcol")
    v("fs", "vac.vcol", "put", "z", "/new")
    whole("g.vcol")
    # while others write, delete and clean
    busy = threading.Event()
    wrong = []

    def others():
        k = 0
        while not busy.is_set():
            for a in (("put", "z", "/t%d" % (k % 3)), ("rm", "/t%d" % ((k + 1) % 3), "-y", "-f"), ("clean",)):
                r = subprocess.run([*WRAP, VCOL, "fs", "g.vcol", *a], cwd=v.dir, capture_output=True, text=True, timeout=600)
                if r.returncode and "rm" not in a:
                    wrong.append(r.stderr)
            k += 1
    t = threading.Thread(target=others)
    t.start()
    try:
        made = 0
        for k in range(6):
            r = subprocess.run([*WRAP, VCOL, "backup", "g.vcol", "b%d.vcol" % k], cwd=v.dir, capture_output=True, text=True, timeout=600)
            if r.returncode:                                                  # cleaned twice in between: said, and nothing stays
                assert not os.path.exists(v.path("b%d.vcol" % k)) and not os.path.exists(v.path("b%d.vcol.data" % k)), r.stderr
            else:
                made += 1
                whole("b%d.vcol" % k)
    finally:
        busy.set()
        t.join()
    assert made and not wrong, (made, wrong[:2])
    print("   %d of 6 backups beside writers" % made)
    # one of them is lost: no copy that looks whole
    os.unlink(v.path("other.vcol.data/1.vcol"))
    v("backup", "other.vcol", "lost.vcol", code=4)
    assert not os.path.exists(v.path("lost.vcol")) and not os.path.exists(v.path("lost.vcol.data"))


def version_bytes(v):
    """what changed inside of long values is kept byte by byte: removals, additions, updates; all versions come back exactly"""
    import random
    r = random.Random(7)
    rows = 60
    text = lambda n: "".join(r.choice("abcdefghijklmnopqrstuvwxyz ,.") for _ in range(n))
    now = [text(r.randrange(4000, 9000)) for _ in range(rows)]
    v.write("t.jsonl", "".join(json.dumps({"id": k, "body": x, "n": k * 3}) + "\n" for k, x in enumerate(now)))
    v("import", "t.jsonl", "t.vcol")
    v("ver", "t.vcol", "init")
    v("ver", "t.vcol", "limits", "--diffs", "100", "--percent", "100")
    states = [list(now)]

    def change(x, what):
        a = r.randrange(0, len(x) - 200)
        n = r.randrange(1, 90)
        return x[:a] + x[a + n:] if what == 0 else x[:a] + text(n) + x[a:] if what == 1 else x[:a] + text(r.randrange(1, 90)) + x[a + n:]
    for step in range(5):
        for k in r.sample(range(rows), 25):
            for _ in range(r.randrange(1, 4)):
                now[k] = change(now[k], r.randrange(3))
            if step == 2 and k % 9 == 0:
                now[k] = ""
            if len(now[k]) < 400:
                now[k] = now[k] + text(900)
            v("set", "t.vcol", "body=" + now[k], "-w", "id = %d" % k)
        v("ver", "t.vcol", "commit", "-m", "step %d" % step)
        states.append(list(now))
    for k in range(2, len(states) + 1):      # what changed, and where, is never compressed (SPEC 19.8)
        b = open(v.path("t.versions/%d.vcol" % k), "rb").read()
        assert b"DIF5" in b, k
    for k, want in enumerate(states):
        got = {x["id"]: x["body"] for x in v.rows("cat", "t.vcol@%d" % (k + 1))}
        assert [got[i] for i in range(rows)] == want, k
    sizes = {f: os.path.getsize(os.path.join(v.path("t.versions"), f)) for f in os.listdir(v.path("t.versions")) if f.endswith(".vcol")}
    assert sizes["1.vcol"] > 4 * max(n for f, n in sizes.items() if f != "1.vcol"), sizes
    one = json.loads(v("ver", "t.vcol", "compare", "1", "2", "--rows", "--json", code=NONE))["rows"][0]["places"]
    assert one and all(c["sign"] == "~" and c["edits"] for c in one)
    for c in one:                                                      # the list alone says how the lengths differ, and what stays stands where it says
        a, b, at, to = states[0][c["row"]].encode(), states[1][c["row"]].encode(), 0, 0
        for e in c["edits"]:
            assert (e["kind"] == "remove") == (e["added"] == 0) and (e["kind"] == "add") == (e["removed"] == 0)
            assert a[at:e["at"]] == b[to:to + e["at"] - at]
            to += e["at"] - at + e["added"]
            at = e["at"] + e["removed"]
        assert a[at:] == b[to:]
    assert "at byte" in v("ver", "t.vcol", "compare", "1", "2", "--rows", code=NONE)
    # a small change in most of many long values, and one in all numbers beside them: the texts are stored as the bytes that come in
    many = ["%d %s" % (k, text(700)) for k in range(1500)]
    v.write("m.jsonl", "".join(json.dumps({"body": x, "n": k}) + "\n" for k, x in enumerate(many)))
    v("import", "m.jsonl", "m.vcol")
    v("init", "m.vcol")
    v("ver", "m.vcol", "init")
    v("sql", "m.vcol", "UPDATE m SET body = 'new ' || body || ' end', n = n + 1 WHERE n < 1300")
    v("ver", "m.vcol", "commit", "-m", "most")
    assert os.path.getsize(v.path("m.versions/2.vcol")) * 20 < os.path.getsize(v.path("m.versions/1.vcol"))
    got = v.rows("cat", "m.vcol@2")
    assert [x["body"] for x in got] == ["new " + x + " end" if k < 1300 else x for k, x in enumerate(many)]
    assert [x["n"] for x in got] == [k + (k < 1300) for k in range(1500)] and [x["body"] for x in v.rows("cat", "m.vcol@1")] == many
    for k in (0, 777, 1299, 1300):
        assert v("get", "m.vcol@2", "-c", "body", "--row", str(k)).rstrip("\n") == ("new " + many[k] + " end" if k < 1300 else many[k])
    v("ver", "t.vcol", "verify")
    v("ver", "t.vcol", "export", "6", "six.vcol")
    assert {x["id"]: x["body"] for x in v.rows("cat", "six.vcol")} == dict(enumerate(states[5]))


def permissions(v):
    v.write("s.csv", CSV)
    v("import", "s.csv", "s.vcol", "--permissions", "append-only")
    v("append", "s.vcol", "s.csv")
    v("set", "s.vcol", "price=1", "-w", "id = 2", code=PERM)
    v("rm", "s.vcol", "-w", "id = 2", "-y", code=PERM)
    assert len(v.rows("cat", "s.vcol")) == 8
    v("perms", "s.vcol", "--set", "all")
    v("set", "s.vcol", "price=1", "-w", "id = 2", "-y")
    v("perms", "s.vcol", "--set", "locked")
    v("cat", "s.vcol", code=PERM)
    v("perms", "s.vcol", "--set", "readonly")
    assert len(v.rows("cat", "s.vcol")) == 8
    v("append", "s.vcol", "s.csv", code=PERM)
    v("import", "s.csv", "t.vcol", "--permissions", "nothing", code=USAGE)



def sealed(v):
    """a sealed file is changed again and again with its key, and stays right; without the key nothing happens to it"""
    v.write("p.csv", CSV)
    v.write("pw", "a long password\n")
    v.write("bad", "another one\n")
    for n in ("me", "other"):
        v("keygen", n, "--pq")
    def bytes_of(name):
        with open(v.path(name), "rb") as f:
            return f.read()
    ways = [("k.vcol", ["--key", "me.key"], ["--seal-key", "me.key"], ["--key", "me.pub"], ["--seal-key", "other.key"]),
            ("w.vcol", ["--password-file", "pw"], ["--seal-password-file", "pw"], ["--password-file", "pw"], ["--seal-password-file", "bad"])]
    for name, seal, key, check, wrong in ways:
        v("import", "p.csv", name)
        v("append", name, "p.csv")                                     # its lock file holds a mark from now on
        v("seal", name, *seal)
        for turn in range(3):
            n = len(v.rows("cat", name, *key))
            v("append", name, "p.csv", *key)
            v("check", name, *check)
            assert len(v.rows("cat", name, *key)) == n + 4, turn
            v("set", name, "price=1.5", "--row", "0", *key)
            v("check", name, *check)
            assert v.rows("head", name, *key)[0]["price"] == 1.5
            v("rm", name, "--row", "1", "-y", *key)
            v("fold", name, *key)
            v("check", name, *check)
            assert len(v.rows("cat", name, *key)) == n + 3 and v("verify", name) is not None
        was = bytes_of(name)
        for no in (wrong, []):                                         # refused, and not a byte is another one
            v("append", name, "p.csv", *no, code=(PERM, FAIL, CORRUPT, DATA, USAGE))
            assert bytes_of(name) == was, no
        v("append", name, "nothing.csv", *key, code=(FAIL, NOTFOUND, DATA))      # a change that fails
        v("check", name, *check)
        assert len(v.rows("cat", name, *key)) == n + 3
        assert not [f for f in os.listdir(v.dir) if ".undo" in f], os.listdir(v.dir)
    v("sql", "d.vcol", "CREATE TABLE t (id int PRIMARY KEY, x text); INSERT INTO t VALUES (1, 'one')", code=(OK, NOTFOUND))
    if v.exists("d.vcol"):
        v("seal", "d.vcol", "--key", "me.key")
        for k in range(2, 6):
            v("sql", "d.vcol", "INSERT INTO t VALUES (%d, 'more')" % k, "--seal-key", "me.key", "--seal-change")
            v("check", "d.vcol", "--key", "me.pub")
        assert len(v.rows("sql", "d.vcol", "SELECT * FROM t", "--seal-key", "me.key")) == 5
    os.mkdir(v.path("src"))
    v.write("src/one.txt", "one")
    v("archive", "a.vcol", "pack", "src")
    v("seal", "a.vcol", "--key", "me.key")
    for k in range(2):
        v.write("two%d.txt" % k, "two")
        v("archive", "a.vcol", "put", "two%d.txt" % k, "--seal-key", "me.key", "--seal-change")
        v("check", "a.vcol", "--key", "me.pub")


def users(v):
    """vcol users: one encrypted file in the data folder; nothing readable in it, no way in without the key"""
    v.write("master", "the password of the file\n")
    v.write("master2", "another password of it\n")
    v.write("short", "elevenbytes\n")
    v.write("ann", "correct horse\n")
    v.write("ann2", "battery staple\n")
    v.write("no", "not this one\n")
    e = {"VCOL_DATA_DIR": v.path("data"), "VCOL_CONFIG_DIR": v.path("conf")}
    file = v.path("data/ucred.vcol")

    def u(*args, key=("--master-file", "master"), **kw):
        return v("users", *args, *key, env=e, **kw)

    def one(name, **kw):
        return json.loads(u("list", name, "--json", **kw))
    assert v("users", "path", env=e).strip() == file
    u("list", code=NOTFOUND)
    u("init", key=("--master-file", "short"), code=(DATA, USAGE, FAIL))
    assert not os.path.exists(file)
    u("init")
    u("init", code=(FAIL, DATA, USAGE))
    assert WINDOWS or os.stat(file).st_mode & 0o777 == 0o600
    assert u("list", "--json") == ""
    assert u("add", "Ann", "--email", "ann@example.org", "--permissions", "insert select", "--password-file", "ann", "--policies", '{"max_failed":2,"lock_minutes":1}') == "1\n"
    assert u("add", "bob", "--oauth-issuer", "https://id.example.com", "--oauth-subject", "4711") == "2\n"
    a = one("ANN")
    assert a["password"] is True and a["permissions"] == "select, insert" and a["status"] == "active" and "argon2" not in json.dumps(a)
    b = one("bob")
    assert b["password"] is False and b["oauth_subject"] == "4711"
    raw = open(file, "rb").read()
    for word in b"Ann", b"example", b"4711", b"argon2", b"user_name", b"password_hash", b"VCLF":
        assert word not in raw, word
    assert sorted(os.listdir(v.path("data"))) in (["ucred.vcol"], ["ucred.vcol", "ucred.vcol.open.lock"])      # no decrypted copy beside it
    # what is refused changes nothing
    was = u("list", "--json")
    for bad in (["add", "ann", "--password-file", "ann"], ["add", "x@y", "--password-file", "ann"], ["add", "carl", "--oauth-issuer", "https://id.example.com", "--oauth-subject", "4711"],
                ["add", "carl", "--no-password"], ["set", "bob", "--email", "ANN@example.org"], ["set", "bob", "--permissions", "fly"], ["set", "bob", "--policies", '{"nonsense":1}'],
                ["set", "bob", "--policies", '{"sign_in":"password"}'], ["set", "bob", "--permissions", "select on x.vcol"], ["set", "bob", "--permissions", 'users on "/x.vcol"'], ["set", "bob", "--permissions", 'select on "/a/../x.vcol"'], ["set", "bob", "--net-key", "12"], ["set", "Ann", "--no-password"]):
        u(*bad, code=(FAIL, DATA, USAGE, NOTFOUND))
    assert u("list", "--json") == was
    # signing in: by name and by address; two wrong ones lock it, then the right one does not help either, also in a new program
    assert u("check", "ann", "--password-file", "ann") == "1\n" == u("check", "Ann@Example.org", "--password-file", "ann")
    u("check", "bob", "--password-file", "ann", code=PERM)
    nobody = v.err
    u("check", "nobody", "--password-file", "ann", code=PERM)
    assert v.err == nobody
    for word in "no", "no", "ann":
        u("check", "ann", "--password-file", word, code=PERM)
        assert v.err == nobody
    assert one("ann")["locked_until_ms"] > 0
    u("set", "ann", "--password-file", "ann2")                         # a new password opens it again
    u("check", "ann", "--password-file", "ann", code=PERM)
    u("check", "ann", "--password-file", "ann2")
    u("set", "ann", "--off")
    u("check", "ann", "--password-file", "ann2", code=PERM)
    assert "switched off" in v.err
    u("set", "ann", "--on", "--must-change")
    u("check", "ann", "--password-file", "ann2")
    assert "has to be changed" in v.err
    u("set", "bob", "--permissions", 'INSERT,select on "/data/*" ; all on /data/shop.vcol; delete on "/data/a ""b"".vcol#main.t"; users')
    assert one("bob")["permissions"] == 'select, insert on "/data/*"; select, insert, update, delete, create, alter, drop, execute on "/data/shop.vcol"; delete on "/data/a ""b"".vcol#main.t"; users', one("bob")["permissions"]
    # an older copy, a changed byte, another key
    old = open(file, "rb").read()
    u("remove", "bob", "-y")
    now = open(file, "rb").read()
    open(file, "wb").write(old)
    u("list", code=CORRUPT)
    for at in 300, len(now) // 2, len(now) - 5:
        open(file, "wb").write(now[:at] + bytes([now[at] ^ 1]) + now[at + 1:])
        u("list", code=(CORRUPT, PERM))
    open(file, "wb").write(now)
    assert u("add", "eve", "--password-file", "ann") == "3\n"          # the number of bob is not given again
    u("rekey", "--new-master-file", "master2")
    u("list", code=PERM)
    assert len(u("list", "--json", key=("--master-file", "master2")).splitlines()) == 2
    # a pair of keys in place of the password
    v("keygen", "me", "--pq")
    v("keygen", "other", "--pq")
    u("rekey", "--new-key", "me.key", key=("--master-file", "master2"))
    assert len(u("list", "--json", key=("--key", "me.key")).splitlines()) == 2
    u("list", key=("--key", "other.key"), code=PERM)
    u("list", key=("--key", "me.pub"), code=USAGE)


def network(v):
    """net serve and its clients over 127.0.0.1: who gets in, what they may do, that nothing leads out of the folder"""
    fp = {n: v("keygen", n, "--pq").strip().split()[-1] for n in ("server", "me", "reader", "other")}
    assert all(re.fullmatch("[0-9a-f]{64}", f) for f in fp.values())
    v.write("s.csv", CSV)
    os.makedirs(v.path("data/sales"))
    v("import", "s.csv", "data/a.vcol")
    v("import", "s.csv", "data/sales/b.vcol")
    v("import", "s.csv", "outside.vcol")
    v.write("data/secret.txt", "x")
    v("sql", "data/shop.vcol", "CREATE TABLE t (id int PRIMARY KEY, x text); INSERT INTO t VALUES (1, 'one')", code=(OK, NOTFOUND))
    base = v.exists("data/shop.vcol")
    v.write("clients.txt", "# who may do what\n%s rwu\n%s r sales   # only this folder\n" % (fp["me"], fp["reader"]))
    if not WINDOWS:
        os.chmod(v.path("clients.txt"), 0o644)
        os.symlink(v.path("outside.vcol"), v.path("data/link.vcol"))
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        at = "127.0.0.1:%d" % s.getsockname()[1]
    p = subprocess.Popen(WRAP + [VCOL, "net", "serve", "data", "--key", "server.key", "--clients", "clients.txt", "--listen", at], cwd=v.dir, stderr=subprocess.PIPE)
    net = lambda what, *a, who="me", server="server.pub", **kw: v("net", what, at, *a, "--key", who + ".key", "--server", server, **kw)
    try:
        assert b"ready" in p.stderr.readline()
        threading.Thread(target=p.stderr.read, daemon=True).start()
        assert json.loads(net("ping"))["rights"] == "rwu"
        net("ping", server=fp["server"])
        host, number = at.split(":")
        silent = [socket.create_connection((host, int(number))) for _ in range(40)]      # strangers that say nothing keep nobody out
        net("ping")
        for x in silent:
            x.close()
        net("ping", server="other.pub", code=PERM)
        assert "ANOTHER SERVER" in v.err
        net("ping", who="other", code=PERM)
        names = [json.loads(x)["path"] for x in net("ls", "--json").splitlines()]
        assert "a.vcol" in names and "sales" in names and "secret.txt" not in names and "link.vcol" not in names, names
        assert [json.loads(x)["path"] for x in net("ls", "--json", who="reader").splitlines()] == ["b.vcol"]
        # there and back
        net("get", "a.vcol", "--progress")
        assert '"progress":"copying"' in v.err and '"whole":' in v.err, v.err
        with open(v.path("a.vcol"), "rb") as f, open(v.path("data/a.vcol"), "rb") as g:
            assert f.read() == g.read()
        assert [json.loads(x) for x in net("cat", "a.vcol", "--json").splitlines()] == v.rows("cat", "a.vcol")
        assert len(net("cat", "a.vcol", "-n", "1", "--json").splitlines()) == 1
        net("cat", "none.vcol", code=NOTFOUND)
        net("get", "a.vcol", code=DATA)
        net("get", "a.vcol", "--force")
        net("put", "outside.vcol", "sales/new.vcol")
        assert v.rows("cat", "data/sales/new.vcol") == v.rows("cat", "outside.vcol")
        net("put", "outside.vcol", "sales/new.vcol", code=DATA)
        net("put", "outside.vcol", "sales/more.vcol", who="reader", code=PERM)
        # only what is new goes over the network: rows at the end, and the same file again
        v.write("big.csv", "id,x\n" + "".join("%d,%d\n" % (i, i * i * 7919 % 1000003) for i in range(400000)))
        v("import", "big.csv", "big.vcol")
        def moved(o):
            line = json.dumps(dict(o, op="net", address=at, key="me.key", server="server.pub"))
            return json.loads(v("work", data=line + "\n").splitlines()[0])["result"]
        size = os.path.getsize(v.path("big.vcol"))
        assert moved({"do": "put", "from": "big.vcol", "path": "big.vcol"})["bytes"] == size
        assert moved({"do": "put", "from": "big.vcol", "path": "big.vcol", "replace": True})["moved"] == 0
        assert moved({"do": "get", "path": "big.vcol", "to": "back.vcol"})["bytes"] == size
        v.write("more.csv", "id,x\n1,2\n")
        v("append", "big.vcol", "more.csv")
        r = moved({"do": "put", "from": "big.vcol", "path": "big.vcol", "replace": True})
        assert r["bytes"] == os.path.getsize(v.path("big.vcol")) and 0 < r["moved"] <= r["bytes"]
        moved({"do": "get", "path": "big.vcol", "to": "back.vcol", "replace": True})
        with open(v.path("back.vcol"), "rb") as f, open(v.path("big.vcol"), "rb") as g:
            assert f.read() == g.read()
        v.write("junk.vcol", "this is no table" * 100)
        net("put", "junk.vcol", "junk.vcol", code=(DATA, FAIL, CORRUPT))
        assert not v.exists("data/junk.vcol") and not [f for f in os.listdir(v.path("data")) if "stage" in f]
        # tasks
        count = lambda path, **kw: json.loads(net("work", json.dumps({"op": "count", "path": path}), **kw))["result"]
        assert count("a.vcol") == 4 and count("b.vcol", who="reader") == 4
        net("work", json.dumps({"op": "delete", "path": "b.vcol", "rows": [0]}), who="reader", code=PERM)
        net("work", json.dumps({"op": "delete", "path": "a.vcol", "rows": [0]}))
        assert count("a.vcol") == 3
        # a deleted value does not leave with the file, also when it is still in the bytes here; -o names the file
        os.makedirs(v.path("in"), exist_ok=True)
        net("get", "a.vcol", "-o", "in/a.vcol")
        assert v.rows("cat", "in/a.vcol") == v.rows("cat", "data/a.vcol")
        v("verify", "in/a.vcol")
        assert "still in its bytes" not in v.err, v.err
        # others change it all the time: a state of it comes nevertheless, and a whole one
        v("import", "big.csv", "fresh.vcol")
        end = threading.Event()
        def rows_come():
            while not end.is_set():
                subprocess.run(WRAP + [VCOL, "append", "data/big.vcol", "more.csv"], cwd=v.dir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        t = threading.Thread(target=rows_come)
        t.start()
        try:
            for k in range(8):
                shutil.copy(v.path("fresh.vcol"), v.path("data/fresh%d.vcol" % k))      # never changed before: its first change alters its prefix
                more = subprocess.Popen(WRAP + [VCOL, "append", "data/fresh%d.vcol" % k, "more.csv"], cwd=v.dir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                net("get", "fresh%d.vcol" % k, "in/fresh.vcol", "--force")
                more.wait()
                v("verify", "in/fresh.vcol")
                net("get", "big.vcol", "in/big.vcol", "--force")
                v("verify", "in/big.vcol")
                assert int(v("wc", "in/big.vcol", "--no-header").split()[0]) >= 400001
        finally:
            end.set()
            t.join()
        if base:
            assert "one" in net("sql", "shop.vcol", "SELECT * FROM t")
            net("sql", "shop.vcol", "INSERT INTO t VALUES (2, 'two')")
            net("get", "shop.vcol", "copy.vcol")
            # a database with rights: only who has all of them gets the file as it is, and what lies beside it
            v("sql", "data/shop.vcol", "CREATE USER seller KEY '%s'; GRANT SELECT ON t TO seller; SET RIGHTS network" % fp["me"])
            assert "one" in net("sql", "shop.vcol", "SELECT * FROM t")
            net("sql", "shop.vcol", "INSERT INTO t VALUES (3, 'three')", code=PERM)
            for what in ("shop.vcol", "shop.qvcol"):
                net("get", what, "stolen.vcol", code=PERM)
                net("put", "outside.vcol", what, "--force", code=PERM)
            for op in ({"op": "read", "path": "shop.vcol", "table": "t"}, {"op": "copy", "path": "shop.vcol", "to": "mine.vcol"}, {"op": "copy", "path": "a.vcol", "to": "shop.vcol", "replace": True}, {"op": "delete", "path": "shop.vcol", "table": "t", "rows": [0]}, {"op": "sql", "path": "shop.vcol", "sql": "DELETE FROM t", "as": None}):
                net("work", json.dumps(op), code=PERM)
            v("sql", "data/shop.vcol", "GRANT ALL ON FILE TO seller WITH GRANT OPTION")
            net("get", "shop.vcol", "copy.vcol", "--force")
            assert len(v.rows("sql", "copy.vcol", "SELECT * FROM t")) == 2
            net("sql", "shop.vcol", "EXPORT DATABASE main TO 'x.sql'", code=(FAIL, PERM, USAGE, NOTFOUND))
            assert not v.exists("x.sql") and not v.exists("data/x.sql")
        # nothing leads out, and the last of two names is not a way round that
        for bad in ("../outside.vcol", "sales/../../outside.vcol", v.path("outside.vcol"), "secret.txt", ".hidden.vcol", "a.vcol\x1e" + "0" * 32, "sales\\b.vcol") + (() if WINDOWS else ("link.vcol",)):
            net("get", bad, "stolen.vcol", code=(USAGE, PERM))
            net("work", json.dumps({"op": "count", "path": bad}), code=(USAGE, PERM))
            assert not v.exists("stolen.vcol")
        net("work", '{"op":"count","path":"a.vcol","path":"../outside.vcol"}', code=(USAGE, PERM))
        net("work", json.dumps({"op": "copy", "path": "a.vcol", "to": "../stolen.vcol"}), code=(USAGE, PERM))
        net("work", json.dumps({"op": "import", "path": "a.vcol", "from": "/etc/passwd"}), code=PERM)
        # rubbish does not stop the server
        for rubbish in (b"", b"GET / HTTP/1.1\r\n\r\n", os.urandom(5000)):
            with socket.create_connection(("127.0.0.1", int(at.split(":")[1])), 10) as s:
                s.sendall(rubbish)
        # who is taken off the list is out
        v.write("clients.txt", "%s r\n" % fp["reader"])
        net("ping", code=PERM)
    finally:
        p.send_signal(signal.SIGTERM) if not WINDOWS else p.kill()
        p.wait(60)
    assert WINDOWS or p.returncode == 0
    if not WINDOWS:
        os.chmod(v.path("clients.txt"), 0o666)
        v("net", "serve", "data", "--key", "server.key", "--clients", "clients.txt", "--listen", at, code=PERM)


def network_users(v):
    """net serve --users: the permissions of each user, up to single tables"""
    fp = {n: v("keygen", n, "--pq").strip().split()[-1] for n in ("server", "boss", "table", "none", "nobody")}
    e = {"VCOL_DATA_DIR": v.path("users"), "VCOL_CONFIG_DIR": v.path("conf")}
    v.write("master", "the password of the file\n")
    os.makedirs(v.path("data/own"))
    v("init", "data/shop.vcol")
    v("init", "data/own/o.vcol")
    v("sql", "data/shop.vcol", "CREATE TABLE a (id int PRIMARY KEY, x text); CREATE TABLE secret_b (id int PRIMARY KEY); INSERT INTO a VALUES (1, 'one')")
    v("sql", "data/own/o.vcol", "CREATE TABLE a (id int PRIMARY KEY)")
    u = lambda *a, **kw: v("users", *a, "--master-file", "master", env=e, **kw)
    u("init")
    root = os.path.realpath(v.path("data")).replace(os.sep, "/")
    u("add", "boss", "--net-key", "boss.pub", "--permissions", "all")
    u("add", "table", "--net-key", fp["table"], "--permissions", 'select on "%s/shop.vcol#main.a"' % root)
    u("add", "none", "--net-key", "none.pub")
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        at = "127.0.0.1:%d" % s.getsockname()[1]
    p = subprocess.Popen(WRAP + [VCOL, "net", "serve", "data", "--key", "server.key", "--users", "--users-master-file", "master", "--listen", at], cwd=v.dir, stderr=subprocess.PIPE, env=dict(os.environ, **e))
    net = lambda what, *a, who="table", **kw: v("net", what, at, *a, "--key", who + ".key", "--server", "server.pub", **kw)
    try:
        assert b"ready" in p.stderr.readline()
        threading.Thread(target=p.stderr.read, daemon=True).start()
        for who in "none", "nobody":
            net("ping", who=who, code=PERM)
        assert json.loads(net("ping", who="boss"))["rights"] == "rwuf"
        assert [json.loads(x)["path"] for x in net("ls", "--json").splitlines()] == ["shop.vcol"]
        assert "one" in net("sql", "shop.vcol", "SELECT * FROM a")
        for bad in ("INSERT INTO a VALUES (2, 'x')", "DELETE FROM a", "DROP TABLE a"):
            net("sql", "shop.vcol", bad, code=PERM)
        net("sql", "shop.vcol", "SELECT * FROM secret_b", code=NOTFOUND)
        net("get", "shop.vcol", code=PERM)
        net("put", "data/own/o.vcol", "shop.vcol", "--force", code=PERM)
        net("sql", "own/o.vcol", "SELECT * FROM a", code=PERM)
        net("work", json.dumps({"op": "sql", "path": "shop.vcol", "sql": "DELETE FROM a", "cap": "all"}), code=PERM)
        net("work", json.dumps({"op": "read", "path": "shop.vcol", "table": "a"}), code=PERM)
        net("get", "shop.vcol", "copy.vcol", who="boss")
        u("set", "table", "--permissions", "all")                      # it runs on
        time.sleep(2.5)
        net("sql", "shop.vcol", "INSERT INTO a VALUES (2, 'two')")
        u("set", "table", "--off")
        net("ping", code=PERM)
    finally:
        p.send_signal(signal.SIGINT)
        p.wait(30)


def kept_triggers(v):
    """--keep and restore for a table with triggers and a computed column"""
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE t (id INT, v INT, twice INT GENERATED ALWAYS AS (v * 2)); CREATE TABLE seen (n INT); CREATE TRIGGER x AFTER INSERT OR UPDATE OR DELETE ON t BEGIN INSERT INTO seen VALUES (1); END; INSERT INTO t (id, v) VALUES (1, 10), (2, 20), (3, 30);")
    v("programs", "s.vcol", "--approve", "--yes")
    table = lambda: [(r["id"], r["v"], r["twice"]) for r in v.rows("cat", "s.vcol", "-t", "t")]
    seen = lambda: v.rows("wc", "s.vcol", "-t", "seen")[0]["rows"]
    was = seen()
    v("set", "s.vcol", "-t", "t", "v=99", "-w", "id = 2", "--keep-days", "30", "--yes")
    assert "version 1" in v.err and table() == [(1, 10, 20), (2, 99, 198), (3, 30, 60)]
    v("rm", "s.vcol", "-t", "t", "-w", "id = 3", "--keep-days", "30", "--label", "gone")
    v.write("more.csv", "id,v\n4,40\n")
    v("append", "s.vcol", "more.csv", "-t", "t", "--keep")
    log = v.rows("log", "s.vcol", "-t", "t")
    assert [(r["version"], r["label"], r["until"] is not None) for r in log] == [(3, None, False), (2, "gone", True), (1, None, True)], log
    assert seen() == was + 3                                          # every trigger ran, once
    v("restore", "s.vcol", "2", "-t", "t", "--keep")
    assert "version 4" in v.err and table() == [(1, 10, 20), (2, 99, 198), (3, 30, 60)] and seen() == was + 3
    v("restore", "s.vcol", "1", "-t", "t", "--yes")
    assert table() == [(1, 10, 20), (2, 20, 40), (3, 30, 60)]
    v("set", "s.vcol", "-t", "t", "v=1", "-w", "id = 1", "--yes")      # and without --keep nothing is kept
    assert "version" not in v.err
    had = v.rows("cat", "s.vcol", "-t", "t")
    v("rm", "s.vcol", "-t", "t", "--all", "--keep", "--yes")          # every row, and back
    assert had and v.rows("cat", "s.vcol", "-t", "t") == []
    v("restore", "s.vcol", str(v.rows("log", "s.vcol", "-t", "t")[0]["version"]), "-t", "t", "--keep")
    assert v.rows("cat", "s.vcol", "-t", "t") == had
    assert len(table()) == 3


def many_files(v):
    """conditions and order over all files of a dataset, and of a set of partitions: the same as when it is done here"""
    import random
    rnd = random.Random(7)
    every = []
    names = ["", "a", "B", "b", "\u00e4", "zz", "a,b"]
    os.mkdir(v.path("d"))
    for f in range(4):
        rows = [{"id": 1000 * f + k, "name": rnd.choice(names), "price": None if rnd.random() < 0.1 else rnd.randrange(400) / 4, "day": "2026-%02d-%02d" % (rnd.randrange(1, 13), rnd.randrange(1, 29))} for k in range(rnd.randrange(50, 400))]
        every += rows
        v.write("in.jsonl", "".join(json.dumps(r) + "\n" for r in rows))
        v("import", "in.jsonl", "d/f%d.vcol" % f)
    v("dataset", "d", "add", *["f%d.vcol" % f for f in range(4)])
    v.write("in.jsonl", "".join(json.dumps(r) + "\n" for r in every))
    v("import", "in.jsonl", "all.vcol")
    v("partitions", "add", "s.ptn.lku", "one", "all.vcol", "--rows", "300")
    v("partitions", "add", "s.ptn.lku", "cut", "all.vcol", "--rows", "170", "--column-sets", "id,name;price")
    v("partitions", "add", "s.ptn.lku", "mixed", "all.vcol", "--by", "shuffle", "--files", "5", "--seed", "3")
    v("partitions", "delete", "s.ptn.lku", "cut", "--ids", "5,6,7,400", "--yes")
    for r, i in zip(every, range(len(every))):
        r["no"] = i

    def order(rows, keys):                                            # the last key first: sorting keeps what is equal in its order
        for name, down in reversed(keys):
            rows = sorted(rows, key=lambda r: (r[name] is None, r[name].encode() if isinstance(r[name], str) else r[name] or 0), reverse=down) if not down else \
                [r for r in rows if r[name] is None] + sorted([r for r in rows if r[name] is not None], key=lambda r: (lambda x: x.encode() if isinstance(x, str) else x)(r[name]), reverse=True)
        return rows

    tests = [(None, lambda r: True), ("price >= 50", lambda r: r["price"] is not None and r["price"] >= 50), ("price < 10 or name = b", lambda r: r["price"] is not None and r["price"] < 10 or r["name"] == "b"),
             ("price is null", lambda r: r["price"] is None), ("price > 20 and name ^= a and day < 2026-06-01", lambda r: r["price"] is not None and r["price"] > 20 and r["name"].startswith("a") and r["day"] < "2026-06-01"),
             ("name = nobody", lambda r: False)]
    sorts = [(None, []), ("price", [("price", 0)]), ("name desc, price", [("name", 1), ("price", 0)]), ("day, id desc", [("day", 0), ("id", 1)]), ("price desc, name", [("price", 1), ("name", 0)])]
    for w, fits in tests:
        for s, keys in sorts:
            for skip, most in ((0, 1000), (3, 20), (90, 7), (5000, 5)):
                more = (["-w", w] if w else []) + (["--sort", s] if s else [])
                want = order([r for r in every if fits(r)], keys)
                got = v.rows("dataset", "d", "read", *more, "--skip", str(skip), "--rows", str(most))
                assert [r["row"] for r in got] == [r["no"] for r in want[skip:skip + most]], (w, s, skip, most)
                assert all((r["id"], r["price"]) == (every[r["row"]]["id"], every[r["row"]]["price"]) for r in got) and "of %d rows" % len(want) in v.err
                if not w and not s or most == 7:
                    continue
                for t in ("one", "cut", "mixed"):
                    have = [r for r in want if t != "cut" or r["no"] not in (5, 6, 7, 400)]
                    got = v.rows("partitions", "read", "s.ptn.lku", t, *more, "--start", str(skip), "--count", str(most))
                    assert [r["row_id"] for r in got] == [r["no"] for r in have[skip:skip + most]], (t, w, s, skip, most)
                    assert all((r["id"], r["price"]) == (every[r["row_id"]]["id"], every[r["row_id"]]["price"]) for r in got) and "of %d rows" % len(have) in v.err
    assert list(v.rows("dataset", "d", "read", "-c", "price,id", "--rows", "1")[0]) == ["row", "price", "id"]
    v("dataset", "d", "read", "--sort", "nothing", code=DATA)
    v("dataset", "d", "read", "--sort", "price,,id", code=USAGE)
    v("partitions", "read", "s.ptn.lku", "one", "-w", "nothing = 1", code=NOTFOUND)
    v("partitions", "read", "s.ptn.lku", "one", "-w", "id = 1", "--ids", "3", code=USAGE)


def how_far(v):
    """--progress and VCOL_PROGRESS: JSON lines that only grow, up to 100 percent. Not asked for: nothing"""
    v.write("big.csv", "id,name,note\n" + "".join("%d,n%d,some text %d\n" % (k, k % 97, k * 7919 % 1000003) for k in range(600000)))

    def steps(*args, env=None):
        v(*args, env=env)
        said = [json.loads(x) for x in v.err.splitlines() if x.startswith('{"progress"')]
        last = {}
        for x in said:
            assert 0 <= x["done"] <= x["total"], x
            if x["done"]:
                assert x["done"] >= last.get(x["progress"], 0) or x["progress"] in ("packing", "running"), said
            last[x["progress"]] = x["done"]
        whole = [x["whole"] for x in said if "whole" in x]            # of the whole command: it never goes back, and the end is not said before it is there
        assert whole == sorted(whole) and all(0 <= w <= 99 for w in whole) and (len(whole) == len(said) or args[0] in ("fs", "partitions")), said
        return set(last)

    assert "reading" in steps("import", "big.csv", "big.vcol", "--progress") and "packing" in steps("import", "big.csv", "b2.vcol", env={"VCOL_PROGRESS": "json"})
    assert not steps("import", "big.csv", "b3.vcol")
    assert "checking" in steps("verify", "big.vcol", "--progress") and "copying" in steps("cp", "big.vcol", "b4.vcol", "--progress")
    assert "packing" in steps("partitions", "add", "s.ptn.lku", "t", "big.vcol", "--rows", "200000", "--progress")
    assert "searching" in steps("partitions", "read", "s.ptn.lku", "t", "--sort", "note", "--count", "3", "--progress")
    v("init", "s.vcol")
    v("import", "big.csv", "s.vcol", "-t", "t")
    assert steps("sql", "s.vcol", "SELECT max(length(note)) FROM t; SELECT count(*) FROM t WHERE note LIKE '%9%'", "--progress") == {"running"}
    v("ver", "big.vcol", "init")
    v("ver", "big.vcol", "branch", "dev")
    v("set", "big.vcol@dev", "name=a", "-w", "id = 5")
    v("ver", "big.vcol", "commit", "dev", "-m", "a")
    v("set", "big.vcol@main", "name=b", "-w", "id = 500000")
    v("ver", "big.vcol", "commit", "main", "-m", "b")
    assert "merging" in steps("ver", "--progress", "big.vcol", "merge", "dev", "--into", "main")
    v("fs", "f.vcol", "make")
    assert steps("fs", "f.vcol", "put", "big.csv", "/a.csv", "--progress") == {"copying"} and steps("fs", "f.vcol", "get", "/a.csv", "a.csv", "--progress") == {"copying"}
    assert open(v.path("a.csv")).read() == open(v.path("big.csv")).read()
    os.mkdir(v.path("docs"))
    v.write("docs/a.csv", open(v.path("big.csv")).read()[:3000000])
    assert "packing" in steps("archive", "ar.vcol", "pack", "docs", "--progress")


def tui_starts(v):
    """vcol tui starts the program beside it with the name of this one, and gives its end back"""
    if WINDOWS:
        return
    here = v.path("bin")
    os.mkdir(here)
    shutil.copy(VCOL, os.path.join(here, "vcol"))
    run = lambda *a, path="": subprocess.run([os.path.join(here, "vcol"), "tui", *a], cwd=v.dir, env=dict(os.environ, PATH=path), capture_output=True, text=True)
    r = run("--ask", ".")
    assert r.returncode == NOTFOUND and "vcol-tui is not there" in r.stderr, r
    v.write("bin/vcol-tui", '#!/bin/sh\necho "$VCOL" "$@"\nexit 7\n')
    os.chmod(v.path("bin/vcol-tui"), 0o755)
    r = run("--ask", "a b.vcol")
    assert (r.returncode, r.stdout) == (7, "%s --ask -- a b.vcol\n" % os.path.realpath(os.path.join(here, "vcol"))), r
    os.mkdir(v.path("else"))
    os.rename(v.path("bin/vcol-tui"), v.path("else/vcol-tui"))
    assert run(path=v.path("else")).returncode == 7


def main():
    base = tempfile.mkdtemp(prefix="vcol_cli_")
    os.environ["VCOL_CONFIG_DIR"] = os.path.join(base, "conf")  # what is approved here is no business of this account
    os.mkdir(os.environ["VCOL_CONFIG_DIR"], 0o700)
    only = os.environ.get("ONLY", "").split()
    tests = [t for t in (usage, look, change, database, queries, autosave, unfinished, history, beside, pages, config, packages, nested, texts, alone, convert, spreadsheet, looks, packed, several, options, documents, machines, replicas, trees_graphs, safety, rescue, together, work, archive, archive_small, branches, viewers, version_bytes, search, app_of, parted_versions, data_files, permissions, network, network_users, sealed, users, terminal, kept_triggers, many_files, how_far, tui_starts) if not only or t.__name__ in only]
    assert not set(only) - {t.__name__ for t in tests}, "there is no test %s" % (set(only) - {t.__name__ for t in tests})
    bad = 0

    def one(t):
        at = time.time()
        try:
            t(T(base, t.__name__))
            return "  PASS  %s (%.1f s)" % (t.__name__, time.time() - at), 0
        except BaseException as e:
            import traceback
            where = [f for f in traceback.extract_tb(e.__traceback__) if f.filename == __file__ or f.filename.endswith("cli.py")]
            return "FAIL  %s, line %s: %s: %s" % (t.__name__, ",".join(str(f.lineno) for f in where), type(e).__name__, e), 1

    with ThreadPoolExecutor(int(os.environ.get("JOBS", "3"))) as x:
        rest = [t for t in tests if t is not terminal]
        for text, b in x.map(one, rest):
            print(text, flush=True)
            bad += b
    if terminal in tests:  # it forks: alone
        text, b = one(terminal)
        print(text)
        bad += b
    if bad:
        print("the files are in", base)
    else:
        shutil.rmtree(base)
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
